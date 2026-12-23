// Worlds on a date (ADR 0037): plato.Epoch and plato.InitialEphemeris, and the shipped real
// solar system against the ephemeris a year later.
#include <plato/assets/asset_registry.hpp>
#include <plato/astro/ephemeris.hpp>
#include <plato/astro/ephemeris_components.hpp>
#include <plato/astro/time_scales.hpp>
#include <plato/core/file.hpp>
#include <plato/core/jobs.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/rails.hpp>
#include <plato/sim/scenario.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

using namespace plato;
using namespace plato::astro;

namespace {

struct Types {
    reflect::TypeRegistry types;
    ecs::ComponentTypes components{types};

    Types() {
        REQUIRE(ecs::register_types(types));
        REQUIRE(sim::register_types(types));
        REQUIRE(sim::register_scenario_types(types));
        REQUIRE(register_types(types));
        REQUIRE(components.add<ecs::Transform>());
        REQUIRE(sim::add_components(components));
        REQUIRE(sim::add_scenario_components(components));
        REQUIRE(add_components(components));
    }

    /// A world of `entities`, not yet placed.
    [[nodiscard]] ecs::World world(std::string_view entities) const {
        const auto def = reflect::from_json<ecs::WorldDef>(
            types, std::format(R"({{"$type": "plato.World@1", "entities": [{}]}})", entities));
        REQUIRE_MESSAGE(def, (def ? std::string() : def.error().message));
        ecs::World world;
        sim::init_frames(world);
        const auto spawned = ecs::spawn_world(world, *def, {.components = &components});
        REQUIRE_MESSAGE(spawned, (spawned ? std::string() : spawned.error().message));
        return world;
    }
};

f64 tdb(std::string_view text) {
    const auto date = parse_utc(text);
    REQUIRE(date);
    return tdb_of(*date);
}

/// What the ephemeris has for `body` as seen from `from`.
sim::StateVector known(std::string_view body, std::string_view from, f64 at) {
    const auto ephemeris = Ephemeris::open(PLATO_KERNELS);
    REQUIRE(ephemeris);
    const auto state = ephemeris->state(body, from, at);
    REQUIRE(state);
    return *state;
}

constexpr std::string_view dated = R"({"name": "date", "components": {
    "plato.Epoch": {"utc": "2026-12-22T18:00:00Z"}}},)";

} // namespace

TEST_CASE("entities start where the ephemeris has them, moving as it says") {
    const Types t;
    const f64 at = tdb("2026-12-22T18:00:00Z");
    ecs::World world = t.world(std::string(dated) + R"(
        {"name": "Mars", "components": {"plato.Transform": {}, "plato.GravityAffected": {},
            "plato.InitialEphemeris": {"body": "Mars", "relative_to": "Sun"}}},
        {"name": "coasting", "components": {"plato.Transform": {}, "plato.Coast": {},
            "plato.InitialEphemeris": {"body": "Moon", "relative_to": "Earth"}}},
        {"name": "ground", "components": {"plato.Transform": {"scale": [2, 2, 2]},
            "plato.ReferenceFrame": {},
            "plato.InitialEphemeris": {"body": "Earth", "relative_to": "Earth", "spin": true}}})");
    // An hour into the world: an hour after its date.
    REQUIRE(apply_initial_ephemerides(world, 3600.0, PLATO_KERNELS));
    CHECK(world.registry().view<InitialEphemeris>().empty());

    const sim::StateVector mars = known("Mars", "Sun", at + 3600.0);
    const ecs::Entity mars_entity = *sim::find_named(world, "Mars");
    CHECK(world.registry().get<ecs::Transform>(mars_entity).position == mars.position);
    CHECK(world.registry().get<sim::GravityAffected>(mars_entity).velocity == mars.velocity);

    const sim::StateVector moon = known("Moon", "Earth", at + 3600.0);
    const ecs::Entity coasting = *sim::find_named(world, "coasting");
    CHECK(world.registry().get<ecs::Transform>(coasting).position == moon.position);
    CHECK(world.registry().get<sim::Coast>(coasting).velocity == moon.velocity);

    const ecs::Entity ground = *sim::find_named(world, "ground");
    const ecs::Transform& placed = world.registry().get<ecs::Transform>(ground);
    CHECK(placed.position == dvec3(0.0));
    CHECK(placed.scale == dvec3(2.0)); // the file's
    CHECK(glm::length(world.registry().get<sim::ReferenceFrame>(ground).angular_velocity) ==
          doctest::Approx(7.292115e-5).epsilon(1e-6));

    // A second time does nothing, date or no date: a saved world goes on as it was.
    REQUIRE(apply_initial_ephemerides(world, 0.0, "no/such/folder", 0.0));
    CHECK(world.registry().get<ecs::Transform>(mars_entity).position == mars.position);
    CHECK(*epoch_of(world) == at);
}

TEST_CASE("facing turns an entity's +x towards a body, its +y to the north") {
    const Types t;
    ecs::World world = t.world(std::string(dated) + R"(
        {"name": "noon ahead", "components": {"plato.Transform": {}, "plato.ReferenceFrame": {},
            "plato.InitialEphemeris": {"body": "Earth", "relative_to": "Earth",
                                       "facing": "Sun"}}})");
    REQUIRE(apply_initial_ephemerides(world, 0.0, PLATO_KERNELS));
    const ecs::Entity entity = *sim::find_named(world, "noon ahead");
    const dquat turn = world.registry().get<ecs::Transform>(entity).rotation;
    const dvec3 sun = glm::normalize(known("Sun", "Earth", tdb("2026-12-22T18:00:00Z")).position);
    CHECK(glm::length(turn * dvec3(1.0, 0.0, 0.0) - sun) < 1e-12);
    CHECK((turn * dvec3(0.0, 1.0, 0.0)).y > 0.999); // the Sun is near the ecliptic
    CHECK(glm::length(world.registry().get<sim::ReferenceFrame>(entity).angular_velocity) == 0.0);

    CHECK(!InitialEphemeris{.body = "Earth", .relative_to = {}, .spin = true, .facing = "Sun"}
               .validate());
}

TEST_CASE("a world starts on another date when asked to") {
    const Types t;
    const std::string entities = std::string(dated) + R"(
        {"name": "Mars", "components": {"plato.Transform": {}, "plato.GravityAffected": {},
            "plato.InitialEphemeris": {"body": "Mars", "relative_to": "Sun"}}})";
    const f64 other = tdb("1999-08-11T11:03:00Z");
    ecs::World world = t.world(entities);
    REQUIRE(apply_initial_ephemerides(world, 100.0, PLATO_KERNELS, other));
    CHECK(world.registry().get<ecs::Transform>(*sim::find_named(world, "Mars")).position ==
          known("Mars", "Sun", other).position);
    const auto epoch = epoch_of(world);
    REQUIRE(epoch);
    REQUIRE(epoch->has_value());
    CHECK(std::abs(**epoch + 100.0 - other) < 1e-3); // kept to the millisecond

    // A date the ephemeris does not reach changes nothing, the epoch included.
    ecs::World late = t.world(entities);
    CHECK(!apply_initial_ephemerides(late, 0.0, PLATO_KERNELS, tdb("2300-01-01")));
    CHECK(*epoch_of(late) == tdb("2026-12-22T18:00:00Z"));
    CHECK(late.registry().view<InitialEphemeris>().size() == 1);
}

TEST_CASE("what cannot be placed is an error that names it") {
    const Types t;
    const auto fails = [&t](const std::string& entities, std::string_view expected) {
        ecs::World world = t.world(entities);
        const auto applied = apply_initial_ephemerides(world, 0.0, PLATO_KERNELS);
        REQUIRE(!applied);
        CAPTURE(applied.error().message);
        CHECK(applied.error().message.find(expected) != std::string::npos);
    };
    const std::string mars = R"({"name": "Mars", "components": {"plato.Transform": {},
        "plato.GravityAffected": {}, "plato.InitialEphemeris": {"body": "Mars"}}})";
    fails(mars, "plato.Epoch");                                           // no date
    fails(std::string(dated) + std::string(dated) + mars, "plato.Epoch"); // two
    fails(std::string(dated) + R"({"name": "lost", "components": {"plato.Transform": {},
        "plato.GravityAffected": {}, "plato.InitialEphemeris": {"body": "Vulcan"}}})",
          "lost");
    fails(std::string(dated) + R"({"name": "dizzy", "components": {"plato.Transform": {},
        "plato.InitialEphemeris": {"body": "Earth", "relative_to": "Earth",
                                   "facing": "Earth"}}})",
          "dizzy");
    CHECK(!Epoch{.utc = "soon"}.validate());
    CHECK(!InitialEphemeris{}.validate());
}

TEST_CASE("the real solar system: after a year, still where the ephemeris has it") {
    const Types t;
    JobSystem jobs({.worker_threads = 1});
    auto assets = assets::AssetRegistry::create(
        {.types = &t.types, .jobs = &jobs, .root = PLATO_ASSET_ROOT, .hot_reload = false});
    REQUIRE(assets);
    const auto text = files::read_text(std::string(PLATO_ASSET_ROOT) +
                                       "/scenarios/real_solar_system.scenario.json");
    REQUIRE(text);
    auto def = reflect::from_json<sim::ScenarioDef>(t.types, *text);
    REQUIRE_MESSAGE(def, (def ? std::string() : def.error().message));
    auto started = sim::ScenarioRun::start(
        *def,
        {.components = &t.components,
         .assets = &*assets,
         .prepare = [](ecs::World& world,
                       f64 time) { return apply_initial_ephemerides(world, time, PLATO_KERNELS); },
         .skip_unknown = true});
    REQUIRE_MESSAGE(started, (started ? std::string() : started.error().message));
    sim::ScenarioRun& run = **started;
    const auto epoch = epoch_of(run.world());
    REQUIRE(epoch);
    REQUIRE(epoch->has_value());

    const auto ephemeris = Ephemeris::open(PLATO_KERNELS);
    REQUIRE(ephemeris);
    // The scenario's masses and turning are the data files'.
    for (const std::string& body : def->record.bodies) {
        CAPTURE(body);
        const ecs::Entity entity = *sim::find_named(run.world(), body);
        CHECK(run.world().registry().get<sim::GravitySource>(entity).gm ==
              doctest::Approx(*ephemeris->gm(body)).epsilon(1e-12));
    }

    /// The furthest each may be from the ephemeris, relative to the Sun (the Moon: to the
    /// Earth), after 30 days and at the end, in metres: half as much again as they are off.
    /// What the simulation leaves out (relativity, asteroids, the planets' flattening) does
    /// that, not its steps.
    struct Limit {
        f64 month;
        f64 year;
    };
    const std::map<std::string, Limit, std::less<>> limits = {
        {"Mercury", {14e3, 85e3}}, {"Venus", {2.6e3, 150e3}}, {"Earth", {1e3, 90e3}},
        {"Moon", {1.5e3, 20e3}},   {"Mars", {210.0, 44e3}},   {"Jupiter", {3.0, 240.0}},
        {"Saturn", {3.0, 410.0}},  {"Uranus", {3.0, 340.0}},  {"Neptune", {3.0, 420.0}},
        {"Pluto", {4.0, 550.0}},
    };
    const auto compare = [&](bool month) {
        std::string report;
        for (const auto& [body, limit] : limits) {
            const std::string_view from = body == "Moon" ? "Earth" : "Sun";
            const auto place = [&](std::string_view name) {
                return sim::world_state(run.world(), *sim::find_named(run.world(), name),
                                        run.time())
                    .position;
            };
            const auto real = ephemeris->state(body, from, **epoch + run.time());
            REQUIRE(real);
            const f64 off = glm::length(place(body) - place(from) - real->position);
            report += std::format(" {} {:.3g} km", body, off / 1000.0);
            CAPTURE(body);
            CHECK(off < (month ? limit.month : limit.year));
        }
        MESSAGE(std::format("after {:.1f} days:{}", run.time() / 86400.0, report));
    };
    while (!run.done()) {
        run.step();
        if (run.time() == 30.0 * 86400.0) {
            compare(true);
        }
    }
    compare(false);
}
