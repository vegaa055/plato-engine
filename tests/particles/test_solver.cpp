// The GPU particle solver (ADR 0034) against the CPU in double precision, on a real
// (headless) device. Skipped without Vulkan, or without the compiled shader.
#include <plato/core/random.hpp>
#include <plato/particles/solver.hpp>
#include <plato/rhi/device.hpp>
#include <plato/sim/gravity.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <optional>
#include <vector>

using namespace plato;
using namespace plato::particles;

namespace {

struct Gpu {
    std::optional<rhi::Device> device;
    std::optional<ParticleSolver> solver;

    explicit Gpu(bool validation = true) {
        auto made = rhi::Device::create(
            {.app_name = "Plato tests", .window = nullptr, .validation = validation});
        if (!made) {
            MESSAGE("Skipped: " << made.error().message);
            return;
        }
        device.emplace(std::move(*made));
        const std::filesystem::path shaders(PLATO_PARTICLE_SHADER_DIR);
        if (!std::filesystem::exists(shaders / "particle_pull.spv")) {
            MESSAGE("Skipped: the shaders were not built (no slangc)");
            return;
        }
        auto created = ParticleSolver::create(*device, shaders);
        REQUIRE_MESSAGE(created.has_value(), (created ? "" : created.error().message));
        solver.emplace(std::move(*created));
    }
    ~Gpu() {
        if (solver) {
            CHECK(device->validation_counts().errors == 0);
        }
    }
    Gpu(const Gpu&) = delete;
    Gpu& operator=(const Gpu&) = delete;
    Gpu(Gpu&&) = delete;
    Gpu& operator=(Gpu&&) = delete;
};

/// `pulling` particles with mass, then tracers, in a ball of `radius`.
sim::ParticleStart ball(u32 pulling, u32 tracers, f64 radius, f64 gm, f64 speed) {
    Pcg32 random(17);
    sim::ParticleStart start;
    start.pulling = pulling;
    for (u32 i = 0; i < pulling + tracers; ++i) {
        const dvec3 out = random.unit_vector();
        const dvec3 along = random.unit_vector();
        const f64 r = radius * std::cbrt(random.uniform());
        start.particles.push_back({.position = r * out,
                                   .velocity = speed * along,
                                   .gm = i < pulling ? gm / pulling : 0.0,
                                   .color = 0xffffffffU});
    }
    return start;
}

std::vector<dvec3> exact_pulls(const sim::ParticleStart& start, const std::vector<dvec3>& at,
                               const sim::ParticleStep& step, f64 softening) {
    sim::GravitySources sources;
    sources.resize(start.pulling);
    for (u32 i = 0; i < start.pulling; ++i) {
        sources.set(i, at[i], start.particles[i].gm);
    }
    std::vector<dvec3> out(at.size());
    sim::gravity_accelerations(sources, at, out, softening);
    for (usize i = 0; i < at.size(); ++i) {
        out[i] += sim::pull_of(step, at[i]);
    }
    return out;
}

/// The root of the mean square error over the root of the mean square.
f64 relative_error(const std::vector<dvec3>& found, const std::vector<dvec3>& exact) {
    f64 off = 0.0;
    f64 all = 0.0;
    for (usize i = 0; i < exact.size(); ++i) {
        const dvec3 d = found[i] - exact[i];
        off += glm::dot(d, d);
        all += glm::dot(exact[i], exact[i]);
    }
    return std::sqrt(off / all);
}

} // namespace

TEST_CASE("the GPU's pulls are the direct sum's, at the size of a room or a galaxy") {
    Gpu gpu;
    if (!gpu.solver) {
        return;
    }
    // Metres, planets' rings, and a galaxy, where r^2 alone would overflow a float.
    for (const f64 size : {1.0, 1e8, 5e20}) {
        CAPTURE(size);
        const f64 step = 1.0;
        const f64 gm = 1e-3 * size * size * size;
        const sim::ParticleStart start = ball(700, 1800, size, gm, 0.0);
        const sim::ParticleStep outside{
            .pulls = {{.position = dvec3(3.0, 1.0, 0.0) * size, .gm = 5.0 * gm},
                      {.position = dvec3(0.1, 0.0, 0.2) * size, .gm = gm, .radius = 0.4 * size}},
            .origin_acceleration = dvec3(0.0, 1e-4, 0.0) * size};
        auto cloud = gpu.solver->add(start, {.step = step, .softening = 0.01 * size}, outside);
        REQUIRE(cloud);
        const auto states = gpu.solver->read_back(*cloud);
        REQUIRE(states);
        std::vector<dvec3> at;
        std::vector<dvec3> found;
        for (usize i = 0; i < states->size(); ++i) {
            CHECK(glm::length((*states)[i].position - start.particles[i].position) < 1e-13 * size);
            at.push_back(start.particles[i].position);
            found.push_back((*states)[i].acceleration);
        }
        const f64 error = relative_error(found, exact_pulls(start, at, outside, 0.01 * size));
        MESSAGE("size ", size, " m: relative error ", error);
        CHECK(error < 1e-5);
    }
}

TEST_CASE("steps are leapfrog's, as the CPU takes them") {
    Gpu gpu;
    if (!gpu.solver) {
        return;
    }
    const f64 step = 0.02;
    const f64 softening = 0.5;
    const sim::ParticleStart start = ball(300, 500, 10.0, 200.0, 2.0);
    const auto outside = [](u32 n) {
        const f64 angle = 0.01 * n;
        return sim::ParticleStep{
            .pulls = {{.position = dvec3(30.0 * std::cos(angle), 0.0, 30.0 * std::sin(angle)),
                       .gm = 400.0,
                       .radius = 1.0}},
            .origin_acceleration = dvec3(0.1 * angle, 0.0, 0.0)};
    };
    auto cloud = gpu.solver->add(start, {.step = step, .softening = softening}, outside(0));
    REQUIRE(cloud);

    std::vector<dvec3> x;
    std::vector<dvec3> v;
    for (const sim::Particle& particle : start.particles) {
        x.push_back(particle.position);
        v.push_back(particle.velocity);
    }
    std::vector<dvec3> a = exact_pulls(start, x, outside(0), softening);
    std::vector<sim::ParticleStep> steps;
    for (u32 n = 1; n <= 150; ++n) { // more than a submission holds
        steps.push_back(outside(n));
        for (usize i = 0; i < x.size(); ++i) {
            v[i] += 0.5 * step * a[i];
            x[i] += step * v[i];
        }
        a = exact_pulls(start, x, steps.back(), softening);
        for (usize i = 0; i < x.size(); ++i) {
            v[i] += 0.5 * step * a[i];
        }
    }
    REQUIRE(gpu.solver->advance(*cloud, steps));
    const auto states = gpu.solver->read_back(*cloud);
    REQUIRE(states);
    std::vector<dvec3> moved;
    std::vector<dvec3> speeds;
    for (const ParticleState& state : *states) {
        moved.push_back(state.position);
        speeds.push_back(state.velocity);
    }
    MESSAGE("after 150 steps: positions off by ", relative_error(moved, x), ", velocities by ",
            relative_error(speeds, v));
    CHECK(relative_error(moved, x) < 1e-4);
    CHECK(relative_error(speeds, v) < 1e-4);
    CHECK(gpu.solver->stats().steps == 150);
    CHECK(gpu.solver->stats().submissions >= 4);

    // The same again gives the same, bit for bit, on the same GPU.
    auto twin = gpu.solver->add(start, {.step = step, .softening = softening}, outside(0));
    REQUIRE(twin);
    for (const sim::ParticleStep& one : steps) {
        REQUIRE(gpu.solver->advance(*twin, {&one, 1})); // a submission each
    }
    const auto again = gpu.solver->read_back(*twin);
    REQUIRE(again);
    bool same = true;
    for (usize i = 0; i < states->size(); ++i) {
        same = same && (*states)[i].position == (*again)[i].position &&
               (*states)[i].velocity == (*again)[i].velocity;
    }
    CHECK(same);
}

TEST_CASE("a slow particle far from the origin loses nothing of its steps") {
    Gpu gpu;
    if (!gpu.solver) {
        return;
    }
    // A float at 1e8 m holds steps of 8 m; these move a centimetre in each.
    sim::ParticleStart start;
    for (int i = 0; i < 300; ++i) {
        start.particles.push_back({.position = dvec3(1e8 - i, -7e7, 3e7 + i),
                                   .velocity = dvec3(0.01, -0.013, 0.0007 * i)});
    }
    auto cloud = gpu.solver->add(start, {.step = 1.0}, {});
    REQUIRE(cloud);
    REQUIRE(gpu.solver->advance(*cloud, std::vector<sim::ParticleStep>(20'000)));
    const auto states = gpu.solver->read_back(*cloud);
    REQUIRE(states);
    f64 worst = 0.0;
    for (usize i = 0; i < states->size(); ++i) {
        const dvec3 expected = start.particles[i].position + 20'000.0 * start.particles[i].velocity;
        worst = std::max(worst, glm::length((*states)[i].position - expected));
    }
    MESSAGE("200 m in centimetre steps at 1e8 m: off by at most ", worst, " m");
    CHECK(worst < 0.01);
}

TEST_CASE("a ring round a planet keeps its orbits, and a halo its energy and momentum") {
    Gpu gpu;
    if (!gpu.solver) {
        return;
    }
    SUBCASE("a ring") {
        sim::ParticleCloud ring;
        ring.disk.count = 20'000;
        ring.disk.inner = 7.4e7;
        ring.disk.outer = 1.4e8;
        const sim::ParticleSystem system{.clouds = {ring}, .step = 60.0};
        const sim::ParticleStep planet{.pulls = {{.gm = 3.7931e16, .radius = 5.8e7}}};
        const sim::ParticleStart start = sim::make_particles(system, planet.pulls);
        auto cloud = gpu.solver->add(start, {.step = 60.0}, planet);
        REQUIRE(cloud);
        REQUIRE(gpu.solver->advance(*cloud, std::vector(5000, planet))); // 3.5 days
        const auto states = gpu.solver->read_back(*cloud);
        REQUIRE(states);
        f64 worst = 0.0;
        for (usize i = 0; i < states->size(); ++i) {
            const f64 before = glm::length(start.particles[i].position);
            const f64 after = glm::length((*states)[i].position);
            worst = std::max(worst, std::abs(after / before - 1.0));
        }
        MESSAGE("ring: radii off by at most ", worst, " after 3.5 days");
        CHECK(worst < 1e-3);
    }
    SUBCASE("a halo") {
        sim::ParticleCloud halo;
        halo.halo = {.count = 2000, .gm = 1000.0, .scale_radius = 10.0};
        const sim::ParticleSystem system{.clouds = {halo}, .step = 0.02, .softening = 0.5};
        const sim::ParticleStart start = sim::make_particles(system, {});
        const auto energy = [&](const std::vector<dvec3>& x, const std::vector<dvec3>& v) {
            sim::GravitySources sources;
            sources.resize(x.size());
            std::vector<i64> self(x.size());
            for (usize i = 0; i < x.size(); ++i) {
                sources.set(i, x[i], start.particles[i].gm);
                self[i] = static_cast<i64>(i);
            }
            std::vector<f64> potential(x.size());
            sim::gravity_potentials(sources, x, self, potential, 0.5);
            f64 total = 0.0;
            for (usize i = 0; i < x.size(); ++i) {
                total += start.particles[i].gm * 0.5 * (glm::dot(v[i], v[i]) + potential[i]);
            }
            return total;
        };
        std::vector<dvec3> x;
        std::vector<dvec3> v;
        for (const sim::Particle& particle : start.particles) {
            x.push_back(particle.position);
            v.push_back(particle.velocity);
        }
        const f64 before = energy(x, v);
        auto cloud = gpu.solver->add(start, {.step = 0.02, .softening = 0.5}, {});
        REQUIRE(cloud);
        REQUIRE(gpu.solver->advance(*cloud, std::vector<sim::ParticleStep>(1000)));
        const auto states = gpu.solver->read_back(*cloud);
        REQUIRE(states);
        dvec3 drift(0.0);
        f64 speed = 0.0;
        for (usize i = 0; i < states->size(); ++i) {
            x[i] = (*states)[i].position;
            v[i] = (*states)[i].velocity;
            drift += v[i] / 2000.0;
            speed += glm::length(v[i]) / 2000.0;
        }
        const f64 change = std::abs(energy(x, v) / before - 1.0);
        MESSAGE("halo, 20 s: energy off by ", change, ", momentum by ", glm::length(drift) / speed);
        CHECK(change < 1e-3);
        CHECK(glm::length(drift) / speed < 1e-4);
    }
}

TEST_CASE("clouds come and go, and wrong ones are refused") {
    Gpu gpu;
    if (!gpu.solver) {
        return;
    }
    ParticleSolver& solver = *gpu.solver;
    CHECK_FALSE(solver.add({}, {.step = 1.0}, {}));
    CHECK_FALSE(solver.add(ball(10, 0, 1.0, 1.0, 0.0), {.step = 0.0}, {}));
    const auto one = solver.add(ball(0, 1, 1.0, 0.0, 1.0), {.step = 1.0}, {});
    const auto two = solver.add(ball(3, 254, 2.0, 1.0, 1.0), {.step = 1.0}, {});
    REQUIRE(one);
    REQUIRE(two);
    CHECK(solver.view(*one).count == 1);
    CHECK(solver.view(*two).count == 257);
    CHECK(solver.view(*two).scale == 2.0);
    solver.remove(*one);
    CHECK_FALSE(solver.has(*one));
    CHECK_FALSE(solver.advance(*one, std::vector<sim::ParticleStep>(1)));
    CHECK(solver.view(*one).count == 0);
    CHECK(solver.advance(*two, std::vector<sim::ParticleStep>(3)));
    CHECK(solver.read_back(*two)->size() == 257);
}
