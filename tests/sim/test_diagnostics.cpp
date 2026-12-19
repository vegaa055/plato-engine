// Diagnostics: potentials against a plain sum, SIMD against scalar; totals against worked
// answers; probes: when they sample, what restarts them, that they see each integrator's
// error and change nothing in the run; their CSV; world files.
#include <plato/core/jobs.hpp>
#include <plato/core/random.hpp>
#include <plato/core/units.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/diagnostics.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>

#include <doctest/doctest.h>

#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <numbers>
#include <string>
#include <vector>

using namespace plato;
using namespace plato::sim;

namespace {

constexpr f64 two_pi = 2.0 * std::numbers::pi;
constexpr f64 big_g = constants::gravitational_constant;

template <class T>
bool same_bits(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(T)) == 0;
}

struct Fixture {
    reflect::TypeRegistry types;
    ecs::ComponentTypes components{types};
    ecs::World world;

    Fixture() {
        REQUIRE(ecs::register_types(types));
        REQUIRE(register_types(types));
        REQUIRE(components.add<ecs::Transform>());
        REQUIRE(add_components(components));
        init_gravity(world);
    }

    ecs::Entity system(const GravitySystem& settings, const GravityProbe* probe) {
        const ecs::Entity entity = world.create();
        world.registry().emplace<ecs::Transform>(entity);
        world.registry().emplace<GravitySystem>(entity, settings);
        if (probe != nullptr) {
            world.registry().emplace<GravityProbe>(entity, *probe);
        }
        return entity;
    }

    ecs::Entity body(ecs::Entity system, const dvec3& position, const dvec3& velocity, f64 gm,
                     bool moves = true) {
        const ecs::Entity entity = world.create();
        world.registry().emplace<ecs::Transform>(entity, ecs::Transform{.position = position});
        if (gm > 0.0) {
            world.registry().emplace<GravitySource>(entity, GravitySource{.gm = gm});
        }
        if (moves) {
            world.registry().emplace<GravityAffected>(entity,
                                                      GravityAffected{.velocity = velocity});
        }
        REQUIRE(ecs::set_parent(world, entity, system));
        return entity;
    }

    /// An eccentric pair (e = 0.5, semi-major axis 1, total gm 1: period 2 pi) about its
    /// centre of mass, starting at apoapsis.
    std::array<ecs::Entity, 2> pair(ecs::Entity system) {
        const f64 gm_a = 0.75;
        const f64 gm_b = 0.25;
        const f64 r = 1.5;
        const f64 v = std::sqrt(2.0 / r - 1.0); // vis-viva
        return {body(system, dvec3(-r * gm_b, 0.0, 0.0), dvec3(0.0, 0.0, v * gm_b), gm_a),
                body(system, dvec3(r * gm_a, 0.0, 0.0), dvec3(0.0, 0.0, -v * gm_a), gm_b)};
    }

    /// `count` stars in a box, from a fixed seed.
    std::vector<ecs::Entity> stars(ecs::Entity system, int count) {
        Pcg32 rng(77);
        std::vector<ecs::Entity> made;
        for (int i = 0; i < count; ++i) {
            const dvec3 at(rng.uniform(-20.0, 20.0), rng.uniform(-20.0, 20.0),
                           rng.uniform(-20.0, 20.0));
            const dvec3 v(rng.uniform(-0.1, 0.1), rng.uniform(-0.1, 0.1), rng.uniform(-0.1, 0.1));
            made.push_back(body(system, at, v, 0.01));
        }
        return made;
    }

    void run(u64 ticks, f64 dt, JobSystem* jobs = nullptr) {
        for (u64 i = 0; i < ticks; ++i, ++tick) {
            step_gravity(world, dt * static_cast<f64>(tick), dt, jobs);
        }
    }

    [[nodiscard]] const GravityRun& gravity_run(ecs::Entity system) const {
        return world.resources().get<GravityRuns>().runs.at(system);
    }
    [[nodiscard]] const ProbeRun& probe(ecs::Entity system) const {
        REQUIRE(gravity_run(system).probe.has_value());
        return *gravity_run(system).probe;
    }

    u64 tick = 0;
};

std::vector<std::string> split(std::string_view text, char separator) {
    std::vector<std::string> parts;
    for (usize from = 0;;) {
        const usize to = text.find(separator, from);
        parts.emplace_back(text.substr(from, to - from));
        if (to == std::string_view::npos) {
            return parts;
        }
        from = to + 1;
    }
}

f64 number(std::string_view text) {
    f64 value = std::nan("");
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    CHECK(error == std::errc{});
    CHECK(end == text.data() + text.size());
    return value;
}

} // namespace

TEST_CASE("potentials: every source's but the body's own, the same bits from any kernel") {
    constexpr usize count = 301; // not a multiple of the four lanes
    Pcg32 rng(5);
    GravitySources sources;
    sources.resize(count);
    std::vector<dvec3> at;
    std::vector<f64> gms;
    std::vector<i64> self;
    for (usize k = 0; k < count; ++k) {
        at.emplace_back(rng.uniform(-50.0, 50.0), rng.uniform(-50.0, 50.0),
                        rng.uniform(-50.0, 50.0));
        gms.push_back(rng.uniform(0.1, 10.0));
        sources.set(k, at[k], gms[k]);
        self.push_back(static_cast<i64>(k));
    }
    JobSystem jobs({.worker_threads = 3});
    for (const f64 softening : {0.0, 0.5}) {
        CAPTURE(softening);
        std::vector<f64> best(count);
        std::vector<f64> scalar(count);
        std::vector<f64> parallel(count);
        gravity_potentials(sources, at, self, best, softening);
        gravity_potentials(sources, at, self, scalar, softening, nullptr, GravityKernel::Scalar);
        gravity_potentials(sources, at, self, parallel, softening, &jobs);
        CHECK(same_bits(best, scalar));
        CHECK(same_bits(best, parallel));
        f64 worst = 0.0;
        for (usize i = 0; i < count; ++i) {
            f64 expected = 0.0;
            for (usize k = 0; k < count; ++k) {
                expected += k == i ? 0.0 : softened_potential(at[k], at[i], gms[k], softening);
            }
            worst = std::max(worst, std::abs(best[i] / expected - 1.0));
        }
        CHECK(worst < 1e-13);

        // With no `self`, a softened body is in its own well too: -gm / eps deeper.
        std::vector<f64> with_own(count);
        gravity_potentials(sources, at, {}, with_own, softening);
        const f64 own = softening > 0.0 ? -gms[3] / softening : 0.0;
        CHECK(with_own[3] == doctest::Approx(best[3] + own).epsilon(1e-13));
    }
}

TEST_CASE("totals of two bodies, worked by hand") {
    // gm 3 and 1, 2 m apart, in SI masses gm / G.
    ParticleState state;
    state.resize(2);
    state.time = 4.0;
    state.position = {dvec3(1.0, 0.0, 0.0), dvec3(-1.0, 0.0, 0.0)};
    state.velocity = {dvec3(0.0, 2.0, 0.0), dvec3(0.0, 0.0, 5.0)};
    GravitySources sources;
    sources.resize(2);
    sources.set(0, state.position[0], 3.0);
    sources.set(1, state.position[1], 1.0);
    const std::array<i64, 2> source_body{0, 1};
    MeasureMemory memory;
    const SystemTotals t = measure_system(state, sources, source_body, 0.0, memory);
    CHECK(t.time == 4.0);
    CHECK(t.mass * big_g == doctest::Approx(4.0));
    CHECK(t.kinetic * big_g == doctest::Approx(0.5 * 3.0 * 4.0 + 0.5 * 25.0));
    CHECK(t.potential * big_g == doctest::Approx(-3.0 * 1.0 / 2.0)); // each pair once
    CHECK(t.energy() * big_g == doctest::Approx(17.0));
    CHECK(glm::length(t.momentum * big_g - dvec3(0.0, 6.0, 5.0)) < 1e-14);
    // x cross v: (0, 0, 2) m 3, and (-1,0,0) x (0,0,5) = (0, 5, 0).
    CHECK(glm::length(t.angular_momentum * big_g - dvec3(0.0, 5.0, 6.0)) < 1e-14);
    CHECK(t.momentum_scale * big_g == doctest::Approx(11.0));
    CHECK(t.angular_momentum_scale * big_g == doctest::Approx(11.0));
    CHECK(glm::length(t.centre - dvec3(0.5, 0.0, 0.0)) < 1e-15);
    CHECK(t.momentum_kept);
    CHECK(t.angular_momentum_kept);
    CHECK(!t.per_unit_mass);

    const SystemTotals soft = measure_system(state, sources, source_body, 1.5, memory);
    CHECK(soft.potential * big_g == doctest::Approx(-3.0 / 2.5)); // sqrt(4 + 2.25)
}

TEST_CASE("held sources and test particles are counted for what they are") {
    GravitySources sources;
    sources.resize(1);
    sources.set(0, dvec3(0.0), 2.0);
    const std::array<i64, 1> held{-1};
    ParticleState state;
    state.resize(1);
    state.position[0] = dvec3(4.0, 0.0, 0.0);
    state.velocity[0] = dvec3(0.0, 0.5, 0.0);
    MeasureMemory memory;
    // A probe about a held sun: nothing that moves has mass, so it counts as 1 kg.
    SystemTotals t = measure_system(state, sources, held, 0.0, memory);
    CHECK(t.per_unit_mass);
    CHECK(t.mass == 1.0);
    CHECK(t.energy() == doctest::Approx(orbital_energy(state.position[0], state.velocity[0], 2.0)));
    CHECK(!t.momentum_kept); // whatever holds the sun takes momentum
    CHECK(t.angular_momentum_kept);
    sources.set(0, dvec3(1.0, 0.0, 0.0), 2.0);
    t = measure_system(state, sources, held, 0.0, memory);
    CHECK(!t.angular_momentum_kept);

    // A planet about a held sun, with a test particle that counts for nothing.
    state.resize(2);
    state.position = {dvec3(4.0, 0.0, 0.0), dvec3(0.0, 9.0, 0.0)};
    state.velocity = {dvec3(0.0, 0.5, 0.0), dvec3(100.0, 0.0, 0.0)};
    sources.resize(2);
    sources.set(0, dvec3(0.0), 2.0);
    sources.set(1, state.position[0], 0.5);
    const std::array<i64, 2> source_body{-1, 0};
    t = measure_system(state, sources, source_body, 0.0, memory);
    CHECK(!t.per_unit_mass);
    CHECK(t.kinetic * big_g == doctest::Approx(0.5 * 0.5 * 0.25));
    CHECK(t.potential * big_g == doctest::Approx(-0.5 * 2.0 / 4.0));
}

TEST_CASE("drift is relative to sizes that do not cancel") {
    SystemTotals start{.kinetic = 1.0, .potential = -3.0, .momentum_scale = 10.0};
    SystemTotals now = start;
    now.kinetic = 1.2;
    now.momentum = dvec3(0.0, 0.1, 0.0);
    CHECK(drift_between(start, now).energy == doctest::Approx(0.1)); // of |E0| = 2
    CHECK(drift_between(start, now).momentum == doctest::Approx(0.01));
    CHECK(drift_between(start, now).angular_momentum == 0.0);
    // Nearly unbound: E0 is rounding, so K + |U| is the size.
    start.potential = -1.0;
    now.potential = -1.0;
    CHECK(drift_between(start, now).energy == doctest::Approx(0.1));
    // From rest, the momentum now is the size.
    start.momentum_scale = 0.0;
    now.momentum_scale = 0.2;
    CHECK(drift_between(start, now).momentum == doctest::Approx(0.5));
}

TEST_CASE("a probe sees each integrator's error, and momentum kept to rounding") {
    struct Case {
        std::string method;
        f64 worst = 0.0;
    };
    std::array<Case, 3> cases{Case{"semi_implicit_euler"}, Case{"leapfrog"}, Case{"yoshida4"}};
    for (Case& c : cases) {
        CAPTURE(c.method);
        Fixture fixture;
        const GravityProbe probe{.every_s = 0.0, .samples = 512};
        const ecs::Entity system = fixture.system({.integrator = {.method = c.method}}, &probe);
        fixture.pair(system);
        fixture.run(500 * 20, two_pi / 500.0); // 20 orbits
        const ProbeRun& run = fixture.probe(system);
        CHECK(run.start.energy() * big_g == doctest::Approx(-0.75 * 0.25 / 2.0)); // -gm gm/2a
        CHECK(run.measured == 10'001);
        c.worst = run.worst.energy;
        // Every one of these methods keeps both to rounding.
        CHECK(run.worst.momentum < 1e-13);
        CHECK(run.worst.angular_momentum < 1e-13);
        MESSAGE(c.method, ": worst energy drift ", run.worst.energy, ", momentum ",
                run.worst.momentum, ", angular momentum ", run.worst.angular_momentum);
        CHECK(run.history.values().front().totals.time == 0.0);
        CHECK(run.history.size() <= 512);
        CHECK(run.history.size() >= 256);
    }
    CHECK(cases[0].worst < 0.1);
    CHECK(cases[1].worst < 0.01 * cases[0].worst);
    CHECK(cases[2].worst < 0.01 * cases[1].worst);
}

TEST_CASE("samples fall on the first tick at or after each is due") {
    const auto times = [](f64 every, f64 dt, u64 ticks) {
        Fixture fixture;
        const GravityProbe probe{.every_s = every};
        const ecs::Entity system = fixture.system({}, &probe);
        fixture.pair(system);
        fixture.run(ticks, dt);
        std::vector<f64> at;
        for (const ProbeSample& sample : fixture.probe(system).history.values()) {
            at.push_back(sample.totals.time);
        }
        return at;
    };
    const std::vector<f64> uneven = times(0.25, 0.1, 10);
    const std::array<f64, 5> expected{0.0, 0.3, 0.5, 0.8, 1.0};
    REQUIRE(uneven.size() == expected.size());
    for (usize i = 0; i < expected.size(); ++i) {
        CHECK(uneven[i] == doctest::Approx(expected[i]));
    }
    // Rounding in the clock neither skips a sample nor takes one twice.
    CHECK(times(0.1, 0.1, 1000).size() == 1001);
    CHECK(times(0.1, 1.0 / 60.0, 6000).size() == 1001);
    CHECK(times(0.0, 0.1, 100).size() == 101);
    CHECK(times(0.01, 0.1, 100).size() == 101); // no more than one a tick
}

TEST_CASE("a change from outside starts a probe afresh; gravity and its integrator do not") {
    Fixture fixture;
    ecs::Registry& registry = fixture.world.registry();
    const GravityProbe probe{};
    const ecs::Entity system = fixture.system({.softening = 0.01}, &probe);
    const auto bodies = fixture.pair(system);
    fixture.run(50, 0.01);
    CHECK(fixture.probe(system).measured == 51);
    const u64 epoch = fixture.gravity_run(system).epoch;

    // Another integrator: its error belongs in the same run.
    registry.get<GravitySystem>(system).integrator.method = "yoshida4";
    fixture.run(10, 0.01);
    CHECK(fixture.probe(system).measured == 61);
    CHECK(fixture.gravity_run(system).epoch == epoch);

    const auto starts_afresh = [&](const char* what) {
        CAPTURE(what);
        const u64 before = fixture.gravity_run(system).epoch;
        fixture.run(1, 0.01);
        CHECK(fixture.gravity_run(system).epoch == before + 1);
        CHECK(fixture.probe(system).measured == 2); // the new start, and this tick
        fixture.run(5, 0.01);
        CHECK(fixture.probe(system).measured == 7);
        CHECK(fixture.probe(system).worst.energy < 1e-3); // the jump is not counted as drift
    };
    registry.get<ecs::Transform>(bodies[0]).position.y += 0.5;
    starts_afresh("a body moved");
    registry.get<GravityAffected>(bodies[1]).velocity *= 1.1;
    starts_afresh("a velocity edited");
    registry.get<GravitySource>(bodies[0]).gm *= 2.0;
    starts_afresh("a gm edited");
    registry.get<GravitySystem>(system).softening = 0.02;
    starts_afresh("the softening edited");
    const ecs::Entity held = fixture.body(system, dvec3(9.0, 0.0, 0.0), dvec3(0.0), 0.1, false);
    starts_afresh("a body joined");
    registry.get<ecs::Transform>(held).position.x = 8.0;
    starts_afresh("a held body moved");
    fixture.world.destroy(held);
    starts_afresh("a body left");

    registry.get<GravityProbe>(system).every_s = 1.0; // the probe's own settings, too
    fixture.run(1, 0.01);
    CHECK(fixture.probe(system).measured == 1);
    registry.remove<GravityProbe>(system);
    fixture.run(1, 0.01);
    CHECK(!fixture.gravity_run(system).probe.has_value());
}

TEST_CASE("probing changes nothing in the run, and its samples are the same with jobs") {
    const auto run = [](const GravityProbe* probe, JobSystem* jobs, const char* method) {
        Fixture fixture;
        const ecs::Entity system =
            fixture.system({.integrator = {.method = method}, .softening = 0.5}, probe);
        const auto stars = fixture.stars(system, 300);
        fixture.run(20, 0.05, jobs);
        std::vector<dvec3> state;
        for (const ecs::Entity star : stars) {
            state.push_back(fixture.world.registry().get<ecs::Transform>(star).position);
            state.push_back(fixture.world.registry().get<GravityAffected>(star).velocity);
        }
        std::string csv = probe != nullptr ? probe_csv_rows("stars", fixture.probe(system)) : "";
        return std::pair(std::move(state), std::move(csv));
    };
    JobSystem jobs({.worker_threads = 3});
    const GravityProbe probe{};
    for (const char* method : {"leapfrog", "dormand_prince45"}) {
        CAPTURE(method);
        const auto plain = run(nullptr, nullptr, method);
        const auto probed = run(&probe, nullptr, method);
        const auto parallel = run(&probe, &jobs, method);
        CHECK(same_bits(plain.first, probed.first));
        CHECK(same_bits(plain.first, parallel.first));
        CHECK(!probed.second.empty());
        CHECK(probed.second == parallel.second);
    }
}

TEST_CASE("the CSV has a column for every number, and gives them back exactly") {
    Fixture fixture;
    const GravityProbe probe{};
    const ecs::Entity system = fixture.system({}, &probe);
    fixture.pair(system);
    fixture.run(7, 0.1);
    const ProbeRun& run = fixture.probe(system);

    const std::string header = probe_csv_header();
    REQUIRE(header.ends_with('\n'));
    const auto columns = split(header.substr(0, header.size() - 1), ',');
    const std::string text = probe_csv_rows("pair", run);
    REQUIRE(text.ends_with('\n'));
    const auto rows = split(std::string_view(text).substr(0, text.size() - 1), '\n');
    REQUIRE(rows.size() == 8);
    const auto column = [&](const std::vector<std::string>& row, std::string_view name) {
        const auto found = std::find(columns.begin(), columns.end(), name);
        REQUIRE(found != columns.end());
        return number(row[static_cast<usize>(found - columns.begin())]);
    };
    for (usize i = 0; i < rows.size(); ++i) {
        const auto row = split(rows[i], ',');
        REQUIRE(row.size() == columns.size());
        const ProbeSample& sample = run.history.values()[i];
        CHECK(row[0] == "pair");
        CHECK(column(row, "time_s") == sample.totals.time);
        CHECK(column(row, "energy_j") == sample.totals.energy());
        CHECK(column(row, "momentum_z_kg_m_s") == sample.totals.momentum.z);
        CHECK(column(row, "angular_momentum_y_kg_m2_s") == sample.totals.angular_momentum.y);
        CHECK(column(row, "energy_drift") == sample.drift.energy);
        CHECK(column(row, "angular_momentum_drift") == sample.drift.angular_momentum);
    }
    CHECK(probe_csv_rows("a \"b\", c", run).starts_with("\"a \"\"b\"\", c\",0,"));
}

TEST_CASE("probes are data: read from world files, checked, and saved") {
    Fixture fixture;
    constexpr std::string_view text = R"({
      "$type": "plato.World@1",
      "entities": [
        { "name": "system",
          "components": { "plato.Transform": {}, "plato.GravitySystem": {},
                          "plato.GravityProbe": { "every_s": 0.5, "samples": 100 } } }
      ]
    })";
    auto def = reflect::from_json<ecs::WorldDef>(fixture.types, text);
    REQUIRE(def);
    REQUIRE(ecs::spawn_world(fixture.world, *def, {.components = &fixture.components}));
    const auto probes = fixture.world.registry().view<GravityProbe>();
    REQUIRE(probes.size() == 1);
    CHECK(fixture.world.registry().get<GravityProbe>(probes.front()) ==
          GravityProbe{.every_s = 0.5, .samples = 100});
    fixture.run(2, 0.1); // a system with no bodies: nothing to measure
    CHECK(!fixture.gravity_run(probes.front()).probe.has_value());
    auto saved = ecs::save_world(fixture.world, fixture.components);
    REQUIRE(saved);
    auto json = reflect::to_json(fixture.types, *saved);
    REQUIRE(json);
    CHECK(json->find("plato.GravityProbe") != std::string::npos);

    const auto refused = [&](std::string_view fields) {
        const std::string doc = R"({"$type": "plato.GravityProbe@1", )" + std::string(fields) + "}";
        return !reflect::from_json<GravityProbe>(fixture.types, doc).has_value();
    };
    CHECK(!refused(R"("every_s": 1)"));
    CHECK(refused(R"("every_s": -1)"));
    CHECK(refused(R"("samples": 3)"));
}
