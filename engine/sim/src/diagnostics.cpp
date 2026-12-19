#include <plato/core/assert.hpp>
#include <plato/core/units.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/diagnostics.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>

namespace plato::sim {

namespace {

f64 relative(f64 change, f64 scale) {
    return scale > 0.0 ? change / scale : 0.0;
}

/// A CSV field: quoted if it has to be.
std::string csv_field(std::string_view text) {
    if (text.find_first_of(",\"\r\n") == std::string_view::npos) {
        return std::string(text);
    }
    std::string quoted = "\"";
    for (const char c : text) {
        if (c == '"') {
            quoted += '"';
        }
        quoted += c;
    }
    quoted += '"';
    return quoted;
}

} // namespace

Drift drift_between(const SystemTotals& start, const SystemTotals& now) noexcept {
    // Below this share of K + |U|, E0 is what is left of two numbers cancelling, and
    // dividing by it would blow any error up.
    constexpr f64 nearly_unbound = 1e-3;
    const f64 sizes = start.kinetic + std::abs(start.potential);
    const f64 size = std::abs(start.energy());
    const f64 energy_scale = size > nearly_unbound * sizes ? size : sizes;
    const auto momentum_scale = [](f64 at_start, f64 at_now) {
        return at_start > 0.0 ? at_start : at_now;
    };
    return {
        .energy = relative(now.energy() - start.energy(), energy_scale),
        .momentum = relative(glm::length(now.momentum - start.momentum),
                             momentum_scale(start.momentum_scale, now.momentum_scale)),
        .angular_momentum =
            relative(glm::length(now.angular_momentum - start.angular_momentum),
                     momentum_scale(start.angular_momentum_scale, now.angular_momentum_scale)),
    };
}

SystemTotals measure_system(const ParticleState& state, const GravitySources& sources,
                            std::span<const i64> source_body, f64 softening, MeasureMemory& memory,
                            JobSystem* jobs) {
    PLATO_ASSERT(source_body.size() == sources.size());
    const usize count = state.size();
    SystemTotals totals;
    totals.time = state.time;

    memory.gm.assign(count, 0.0);
    memory.self.assign(count, -1);
    usize held = 0;
    for (usize k = 0; k < source_body.size(); ++k) {
        if (const i64 body = source_body[k]; body >= 0) {
            memory.gm[static_cast<usize>(body)] = sources.gm()[k];
            memory.self[static_cast<usize>(body)] = static_cast<i64>(k);
        } else if (sources.gm()[k] > 0.0) {
            ++held;
            totals.momentum_kept = false;
            if (sources.x()[k] != 0.0 || sources.y()[k] != 0.0 || sources.z()[k] != 0.0) {
                totals.angular_momentum_kept = false;
            }
        }
    }
    totals.per_unit_mass =
        std::none_of(memory.gm.begin(), memory.gm.end(), [](f64 gm) { return gm > 0.0; });

    // Summing m phi over the bodies counts a pair of moving bodies twice, once from each
    // end, and a moving body's pair with a held one once. Adding the held ones' potential
    // again makes every pair count twice; half of that is the energy.
    memory.potential.resize(count);
    gravity_potentials(sources, state.position, memory.self, memory.potential, softening, jobs);
    memory.held_potential.assign(count, 0.0);
    if (held > 0) {
        memory.held.resize(held);
        for (usize k = 0, next = 0; k < source_body.size(); ++k) {
            if (source_body[k] < 0 && sources.gm()[k] > 0.0) {
                memory.held.set(next++, {sources.x()[k], sources.y()[k], sources.z()[k]},
                                sources.gm()[k]);
            }
        }
        gravity_potentials(memory.held, state.position, {}, memory.held_potential, softening, jobs);
    }

    dvec3 moment(0.0);
    for (usize i = 0; i < count; ++i) {
        const f64 m = totals.per_unit_mass ? 1.0 : memory.gm[i] / constants::gravitational_constant;
        const dvec3& x = state.position[i];
        const dvec3& v = state.velocity[i];
        const f64 speed = glm::length(v);
        totals.mass += m;
        totals.kinetic += 0.5 * m * glm::dot(v, v);
        totals.potential += 0.5 * m * (memory.potential[i] + memory.held_potential[i]);
        totals.momentum += m * v;
        totals.angular_momentum += m * glm::cross(x, v);
        totals.momentum_scale += m * speed;
        totals.angular_momentum_scale += m * glm::length(x) * speed;
        moment += m * x;
    }
    if (totals.mass > 0.0) {
        totals.centre = moment / totals.mass;
    }
    return totals;
}

Result<> GravityProbe::validate() const {
    if (!(every_s >= 0.0) || !std::isfinite(every_s)) {
        return fail(ErrorCode::InvalidData, "every_s must be 0 or more seconds, not {}", every_s);
    }
    if (samples < 16 || samples > 1'000'000) {
        return fail(ErrorCode::InvalidData, "samples must be 16 to 1 000 000, not {}", samples);
    }
    return {};
}

void ProbeRun::begin(const GravityProbe& probe, u64 system_epoch, const SystemTotals& totals) {
    settings = probe;
    epoch = system_epoch;
    start = totals;
    latest = {.totals = totals, .drift = {}};
    worst = {};
    measured = 1;
    history = ThinnedHistory<ProbeSample>(probe.samples);
    history.add(latest);
}

bool ProbeRun::due(f64 time, f64 dt) const noexcept {
    if (!(settings.every_s > 0.0)) {
        return true;
    }
    // Counted from the start, so rounding never adds up: due once `time` is in a later
    // interval than the latest sample. A tick that ends on a boundary, give or take
    // rounding, has reached it.
    const f64 slack = 1e-6 * dt;
    const auto interval = [&](f64 t) {
        return std::floor((t - start.time + slack) / settings.every_s);
    };
    return interval(time) > interval(latest.totals.time);
}

void ProbeRun::add(const SystemTotals& totals) {
    latest = {.totals = totals, .drift = drift_between(start, totals)};
    worst.energy = std::max(worst.energy, std::abs(latest.drift.energy));
    worst.momentum = std::max(worst.momentum, latest.drift.momentum);
    worst.angular_momentum = std::max(worst.angular_momentum, latest.drift.angular_momentum);
    ++measured;
    history.add(latest);
}

std::string probe_csv_header() {
    return "system,time_s,kinetic_j,potential_j,energy_j,"
           "momentum_x_kg_m_s,momentum_y_kg_m_s,momentum_z_kg_m_s,"
           "angular_momentum_x_kg_m2_s,angular_momentum_y_kg_m2_s,angular_momentum_z_kg_m2_s,"
           "centre_x_m,centre_y_m,centre_z_m,"
           "energy_drift,momentum_drift,angular_momentum_drift\n";
}

std::string probe_csv_rows(std::string_view system, const ProbeRun& run) {
    const std::string name = csv_field(system);
    std::string out;
    for (const ProbeSample& sample : run.history.values()) {
        const SystemTotals& t = sample.totals;
        std::format_to(std::back_inserter(out),
                       "{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{},{}\n", name, t.time,
                       t.kinetic, t.potential, t.energy(), t.momentum.x, t.momentum.y, t.momentum.z,
                       t.angular_momentum.x, t.angular_momentum.y, t.angular_momentum.z, t.centre.x,
                       t.centre.y, t.centre.z, sample.drift.energy, sample.drift.momentum,
                       sample.drift.angular_momentum);
    }
    return out;
}

Result<> register_diagnostic_types(reflect::TypeRegistry& types) {
    if (auto added = types.add<GravityProbe>("plato.GravityProbe"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    return {};
}

} // namespace plato::sim
