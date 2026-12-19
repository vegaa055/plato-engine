// Bodies on rails in a world: orbits and their frames, craft that coast from body to body
// (becoming children of each), N-body gravity from sources on rails, world files.
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/rails.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <tuple>

using namespace plato;
using namespace plato::sim;

namespace {

constexpr f64 tick = 1.0 / 60.0;
constexpr f64 planet_gm = 33'000.0;
constexpr f64 moon_gm = 660.0;

/// A planet, a moon with turned axes, a station in a low orbit, and a craft with a part.
constexpr std::string_view planet_and_moon = R"({
  "$type": "plato.World@1",
  "entities": [
    { "name": "planet",
      "components": { "plato.Transform": { "position": [5000, 0, -2000] },
                      "plato.ReferenceFrame": { "extent": 2000 },
                      "plato.GravitySource": { "gm": 33000, "radius": 30 } },
      "children": [
        { "name": "moon",
          "components": { "plato.Transform": { "rotation": [0.921061, 0.158979, 0.317958, 0.158979] },
                          "plato.ReferenceFrame": {},
                          "plato.GravitySource": { "gm": 660, "radius": 8 },
                          "plato.Orbit": { "elements": { "semi_major_axis": 300, "eccentricity": 0.05,
                                                         "inclination": 0.1, "mean_anomaly": 2.0 },
                                           "epoch": 10 } } },
        { "name": "station",
          "components": { "plato.Transform": {},
                          "plato.Orbit": { "elements": { "semi_major_axis": 70 } } } },
        { "name": "craft",
          "components": { "plato.Transform": { "position": [60, 0, 0] },
                          "plato.Coast": { "velocity": [0, -4.91, -30.37], "lookahead": 100 } },
          "children": [ { "name": "part",
                          "components": { "plato.Transform": { "position": [1, 2, 3] } } } ] }
      ] }
  ]
})";

struct Fixture {
    reflect::TypeRegistry types;
    ecs::ComponentTypes components{types};
    ecs::World world;
    ecs::Schedule schedule;
    f64 time = 0.0;

    explicit Fixture(std::string_view text = planet_and_moon) {
        REQUIRE(ecs::register_types(types));
        REQUIRE(register_types(types));
        REQUIRE(components.add<ecs::Transform>());
        REQUIRE(add_components(components));
        init_frames(world);
        init_gravity(world);
        ecs::add_transform_systems(schedule);
        add_frame_systems(schedule);
        add_rail_systems(schedule);
        add_gravity_systems(schedule);
        if (!text.empty()) {
            const auto def = reflect::from_json<ecs::WorldDef>(types, text);
            REQUIRE_MESSAGE(def, (def ? std::string() : def.error().message));
            REQUIRE(ecs::spawn_world(world, *def, {.components = &components}));
            place_on_rails(world, 0.0);
        }
    }

    void step(f64 dt = tick) {
        const ecs::SystemContext context{.dt = dt, .time = time};
        schedule.run(ecs::Phase::Sim, world, context);
        schedule.run(ecs::Phase::PostSim, world, context);
        time += dt;
    }

    [[nodiscard]] ecs::Entity named(std::string_view name) const {
        for (auto [entity, each] : world.registry().view<ecs::Name>().each()) {
            if (each.value == name) {
                return entity;
            }
        }
        FAIL("no entity named ", std::string(name));
        return ecs::null_entity;
    }
    template <class T>
    [[nodiscard]] T& get(std::string_view name) {
        return world.registry().get<T>(named(name));
    }
    /// The craft's state as it is, in the planet's frame.
    [[nodiscard]] StateVector craft_from_planet() {
        const ecs::Entity craft = named("craft");
        return world.resources().get<Frames>().state(
            {.position = world.registry().get<ecs::Transform>(craft).position,
             .velocity = world.registry().get<Coast>(craft).velocity},
            ecs::parent_of(world.registry(), craft), named("planet"));
    }
};

} // namespace

TEST_CASE("orbits: bodies, frames and their extents follow the time") {
    Fixture f;
    const Orbit orbit = f.get<Orbit>("moon");
    const auto at = [&](f64 time) {
        return state_of(orbit.elements, planet_gm + moon_gm, time - 10.0);
    };
    // Placed at once, with no streak from where the file had it.
    CHECK(glm::length(f.get<ecs::WorldTransform>("moon").value.position - at(0.0).position) < 1e-9);
    CHECK(f.get<ecs::PreviousWorldTransform>("moon").value ==
          f.get<ecs::WorldTransform>("moon").value);

    for (u32 i = 0; i < 1000; ++i) {
        f.step();
    }
    CHECK(glm::length(f.get<ecs::Transform>("moon").position - at(f.time).position) < 1e-9);
    const ReferenceFrame frame = f.get<ReferenceFrame>("moon");
    CHECK(glm::length(frame.velocity - at(f.time).velocity) < 1e-9);
    CHECK(frame.extent == doctest::Approx(sphere_of_influence(300.0, moon_gm, planet_gm)));
    CHECK(f.get<ReferenceFrame>("planet").extent == 2000.0); // not on rails: its own
    // A body with no gm of its own goes round by its parent's.
    CHECK(glm::length(f.get<ecs::Transform>("station").position) == doctest::Approx(70.0));
    CHECK(orbit_gm(f.world.registry(), f.named("station")) == planet_gm);
    CHECK(orbit_gm(f.world.registry(), f.named("moon")) == planet_gm + moon_gm);
    CHECK(orbit_gm(f.world.registry(), f.named("planet")) == 0.0);

    // One step of a thousand years gives what stepping would: the time is all that counts.
    // (Without the craft, whose way past the moon would have to be searched all that time.)
    f.world.destroy(f.named("craft"));
    f.step(3.0e10);
    CHECK(glm::length(f.get<ecs::Transform>("moon").position - at(f.time).position) < 1e-9);

    // The bodies are known by entity; editing one makes a new version, ticking does not.
    const Celestials& celestials = f.world.resources().get<Celestials>();
    CHECK(celestials.entities.size() == 2);
    CHECK(celestials.find(f.named("planet")) == 0);
    CHECK(celestials.find(f.named("moon")) == 1);
    CHECK(celestials.find(f.named("station")) == -1);
    const u64 version = celestials.version;
    f.step();
    CHECK(celestials.version == version);
    f.get<Orbit>("moon").elements.eccentricity = 0.1;
    f.step();
    CHECK(celestials.version == version + 1);
    // Its extent is its own again if asked.
    f.get<Orbit>("moon").sets_extent = false;
    f.get<ReferenceFrame>("moon").extent = 12.0;
    f.step();
    CHECK(f.get<ReferenceFrame>("moon").extent == 12.0);
}

TEST_CASE("a craft coasts from the planet to its moon, along the path shown") {
    Fixture f;
    f.step();
    const ecs::Entity craft = f.named("craft");
    const ecs::Registry& registry = f.world.registry();
    const ecs::Entity planet = f.named("planet");
    const ecs::Entity moon = f.named("moon");
    const ConicPath shown = f.get<CoastRun>("craft").path; // as worked out at the start
    CHECK(shown.end() >= 100.0);
    const CelestialSystem system = f.world.resources().get<Celestials>().system;

    u32 changes = 0;
    ecs::Entity parent = planet;
    StateVector before = f.craft_from_planet();
    while (f.time < 95.0) {
        f.step();
        const ecs::Entity now = ecs::parent_of(registry, craft);
        changes += now != parent ? 1 : 0;
        const ConicSegment& segment = shown.at(f.time);
        REQUIRE(now == (segment.body == 0 ? planet : moon));
        const StateVector expected = system.convert(segment.at(f.time), segment.body, 0, f.time);
        const StateVector state = f.craft_from_planet();
        REQUIRE(glm::length(state.position - expected.position) < 1e-6);
        REQUIRE(glm::length(state.velocity - expected.velocity) < 1e-6);

        // Drawn without a jump, in whichever frame: the previous transform is where it was.
        const Frames then = Frames::build(registry, 0.0);
        const dvec3 was = then.point(
            registry.get<ecs::PreviousWorldTransform>(craft).value.position, now, planet);
        REQUIRE(glm::length(was - before.position) < 1e-6);
        // Its part goes with it.
        const dvec3 part = registry.get<ecs::WorldTransform>(f.named("part")).value.position;
        REQUIRE(glm::length(part - registry.get<ecs::WorldTransform>(craft).value.position) ==
                doctest::Approx(std::sqrt(14.0)));
        before = state;
        parent = now;
    }
    CHECK(changes >= 2); // to the moon, and back

    // In one leap, through every sphere on the way, to the same place.
    Fixture leap;
    leap.step(f.time);
    CHECK(ecs::parent_of(leap.world.registry(), leap.named("craft")) ==
          (parent == planet ? leap.named("planet") : leap.named("moon")));
    CHECK(glm::length(leap.craft_from_planet().position - before.position) < 1e-5);
}

TEST_CASE("a craft flies the same path at any time warp, bit for bit") {
    const auto fly = [](u64 stride) {
        Fixture f;
        u32 visits = 0;
        ecs::Entity parent = f.named("planet");
        u64 elapsed = 0;
        while (elapsed < 60'000) { // 1000 s: fly-by after fly-by
            const f64 from = static_cast<f64>(elapsed) * tick;
            elapsed += stride;
            const f64 to = static_cast<f64>(elapsed) * tick;
            move_orbits(f.world, to);
            move_coasts(f.world, from, to);
            const ecs::Entity now = ecs::parent_of(f.world.registry(), f.named("craft"));
            visits += now != parent ? 1 : 0;
            parent = now;
        }
        CHECK_FALSE(f.get<CoastRun>("craft").landed);
        return std::tuple(f.get<ecs::Transform>("craft").position, f.get<Coast>("craft").velocity,
                          visits);
    };
    const auto [position, velocity, visits] = fly(1);
    CHECK(visits >= 4);
    for (const u64 stride : std::array<u64, 5>{3, 16, 100, 2500, 60'000}) {
        CAPTURE(stride);
        const auto [at, moving, seen] = fly(stride);
        CHECK(at == position);
        CHECK(moving == velocity);
    }
}

TEST_CASE("a burn changes a coast's path; a surface ends it; a bad parent is an error") {
    Fixture f;
    f.step();
    const Conic first = f.get<CoastRun>("craft").path.segments.front().orbit;
    f.get<Coast>("craft").velocity *= 0.95;
    f.step();
    const Conic second = f.get<CoastRun>("craft").path.segments.front().orbit;
    CHECK(second.energy() < first.energy());
    // Left alone, a path is kept, not worked out afresh.
    f.step();
    CHECK(f.get<CoastRun>("craft").path.segments.front().orbit.energy() == second.energy());

    // All but stopped: it falls, and rests where it comes down.
    f.get<Coast>("craft").velocity = dvec3(0.0, 0.0, -2.0);
    for (u32 i = 0; i < 60 * 10; ++i) {
        f.step();
    }
    CHECK(f.get<CoastRun>("craft").landed);
    const dvec3 rest = f.get<ecs::Transform>("craft").position;
    CHECK(glm::length(rest) == doctest::Approx(30.0));
    CHECK(f.get<Coast>("craft").velocity == dvec3(0.0));
    f.step();
    CHECK(f.get<ecs::Transform>("craft").position == rest);
    // Launched again.
    f.get<Coast>("craft").velocity = rest * 1.0;
    f.step();
    CHECK_FALSE(f.get<CoastRun>("craft").landed);
    CHECK(glm::length(f.get<ecs::Transform>("craft").position) > 30.0);

    // Under the station, which pulls nothing: it says so and stays.
    REQUIRE(ecs::set_parent(f.world, f.named("craft"), f.named("station")));
    const dvec3 there = f.get<ecs::Transform>("craft").position;
    f.step();
    CHECK_FALSE(f.get<CoastRun>("craft").error.empty());
    CHECK(f.get<ecs::Transform>("craft").position == there);
    REQUIRE(ecs::set_parent(f.world, f.named("craft"), f.named("planet")));
    f.step();
    CHECK(f.get<CoastRun>("craft").error.empty());
    CHECK(f.get<ecs::Transform>("craft").position != there);
}

TEST_CASE("N-body gravity from sources on rails") {
    // Two bodies about their barycentre, and something small at the L4 of the pair: once
    // with the pair on rails, once with all of them integrated.
    const f64 m1 = 1000.0;
    const f64 m2 = 10.0;
    const f64 total = m1 + m2;
    const StateVector pair = state_of({.semi_major_axis = 50.0, .eccentricity = 0.1}, total);
    const StateVector l4 = lagrange_points(pair, m1, m2)[3];
    const f64 period = plato::tau / mean_motion(50.0, total);

    const auto run = [&](bool rails) {
        Fixture f{""};
        ecs::Registry& registry = f.world.registry();
        const ecs::Entity system = f.world.create();
        registry.emplace<ecs::Transform>(system);
        registry.emplace<GravitySystem>(system,
                                        GravitySystem{.integrator = {.method = "yoshida4"}});
        registry.emplace<GravityProbe>(system);
        const auto add = [&](const StateVector& state, f64 gm, bool affected) {
            const ecs::Entity entity = f.world.create();
            registry.emplace<ecs::Transform>(entity, ecs::Transform{.position = state.position});
            if (gm > 0.0) {
                registry.emplace<GravitySource>(entity, GravitySource{.gm = gm});
            }
            if (affected) {
                registry.emplace<GravityAffected>(entity,
                                                  GravityAffected{.velocity = state.velocity});
            }
            REQUIRE(ecs::set_parent(f.world, entity, system));
            return entity;
        };
        // About the barycentre: each on the pair's ellipse, scaled by the other's share.
        const auto about_barycentre = [&](const StateVector& s, f64 by) {
            return StateVector{.position = s.position - pair.position * by,
                               .velocity = s.velocity - pair.velocity * by};
        };
        const ecs::Entity big = add(about_barycentre({}, m2 / total), m1, !rails);
        const ecs::Entity little = add(about_barycentre(pair, m2 / total), m2, !rails);
        const ecs::Entity small = add(about_barycentre(l4, m2 / total), 0.0, true);
        if (rails) {
            const f64 share1 = m2 / total;
            const f64 share2 = m1 / total;
            registry.emplace<Orbit>(big, Orbit{.elements = {.semi_major_axis = 50.0 * share1,
                                                            .eccentricity = 0.1,
                                                            .argument_of_periapsis = plato::pi},
                                               .gm = total * share1 * share1 * share1});
            registry.emplace<Orbit>(
                little, Orbit{.elements = {.semi_major_axis = 50.0 * share2, .eccentricity = 0.1},
                              .gm = total * share2 * share2 * share2});
        }
        const u32 steps = 4000;
        for (u32 i = 0; i < steps; ++i) {
            f.step(5.0 * period / steps);
        }
        const GravityRun& done = f.world.resources().get<GravityRuns>().runs.at(system);
        CHECK(done.rails.size() == (rails ? 2U : 0U));
        // Moving along its rail is not an outside change: the probe kept its whole run.
        REQUIRE(done.probe);
        CHECK(done.probe->measured == steps + 1);
        return registry.get<ecs::Transform>(small).position;
    };
    const dvec3 on_rails = run(true);
    const dvec3 integrated = run(false);
    CHECK(glm::length(on_rails - integrated) < 1e-5);
}

TEST_CASE("orbits and coasts: checks, and world files") {
    CHECK(Orbit{}.validate());
    CHECK_FALSE(Orbit{.elements = {.eccentricity = 1.0}}.validate());
    CHECK_FALSE(Orbit{.epoch = std::nan("")}.validate());
    CHECK_FALSE(Orbit{.gm = -1.0}.validate());
    CHECK(Coast{}.validate());
    CHECK_FALSE(Coast{.velocity = dvec3(std::nan(""))}.validate());
    CHECK_FALSE(Coast{.lookahead = -1.0}.validate());
    CHECK_FALSE(GravitySource{.gm = 1.0, .radius = -1.0}.validate());

    Fixture f;
    for (u32 i = 0; i < 60; ++i) {
        f.step();
    }
    const auto saved = ecs::save_world(f.world, f.components);
    REQUIRE(saved);
    const auto json = reflect::to_json(f.types, *saved);
    REQUIRE(json);
    CHECK(json->find("plato.Orbit") != std::string::npos);
    CHECK(json->find("CoastRun") == std::string::npos); // derived
    // Loaded again, it goes on as it would have.
    Fixture again{*json};
    again.time = f.time;
    place_on_rails(again.world, again.time);
    for (u32 i = 0; i < 60; ++i) {
        f.step();
        again.step();
    }
    CHECK(glm::length(again.craft_from_planet().position - f.craft_from_planet().position) < 1e-9);
    CHECK(again.get<ecs::Transform>("moon").position == f.get<ecs::Transform>("moon").position);
}
