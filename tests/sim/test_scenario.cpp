// Scenarios (ADR 0025): their checks, initial orbits, states in the world's axes,
// recording, determinism, and the Sun-Earth-Moon scenario that ships in assets/.
#include <plato/assets/asset_registry.hpp>
#include <plato/core/file.hpp>
#include <plato/core/jobs.hpp>
#include <plato/core/units.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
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
#include <memory>
#include <numbers>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace plato;
using namespace plato::sim;

namespace {

struct Types {
    reflect::TypeRegistry types;
    ecs::ComponentTypes components{types};

    Types() {
        REQUIRE(ecs::register_types(types));
        REQUIRE(register_types(types));
        REQUIRE(register_scenario_types(types));
        REQUIRE(components.add<ecs::Transform>());
        REQUIRE(add_components(components));
        REQUIRE(add_scenario_components(components));
    }

    [[nodiscard]] ScenarioDef read(std::string_view text) const {
        auto def = reflect::from_json<ScenarioDef>(types, text);
        REQUIRE_MESSAGE(def, (def ? std::string() : def.error().message));
        return *def;
    }

    [[nodiscard]] std::unique_ptr<ScenarioRun> start(const ScenarioDef& def,
                                                     JobSystem* jobs = nullptr) const {
        auto run = ScenarioRun::start(def, {.components = &components, .jobs = jobs});
        REQUIRE_MESSAGE(run, (run ? std::string() : run.error().message));
        return std::move(*run);
    }
};

/// A star, a planet round it and a moon round the planet, all moving under gravity: the
/// planet's and moon's starts given as orbits. Sizes chosen so a run is quick.
constexpr std::string_view three_bodies = R"({
  "$type": "plato.Scenario@1",
  "duration": 2000, "tick": 5,
  "record": { "every": 100, "bodies": ["planet", "moon"], "relative_to": "star",
              "systems": ["system"] },
  "world": { "time": 50, "entities": [
    { "name": "system",
      "components": { "plato.Transform": {}, "plato.ReferenceFrame": {},
                      "plato.GravitySystem": { "integrator": { "method": "yoshida4",
                                                               "max_step": 1 } } },
      "children": [
        { "name": "star", "components": { "plato.Transform": {},
            "plato.GravitySource": { "gm": 1e6 }, "plato.GravityAffected": {} } },
        { "name": "moon", "components": { "plato.Transform": {},
            "plato.GravitySource": { "gm": 10 }, "plato.GravityAffected": {},
            "plato.InitialOrbit": { "around": "planet",
                                    "elements": { "semi_major_axis": 20, "eccentricity": 0.1,
                                                  "inclination": 0.3 } } } },
        { "name": "planet", "components": { "plato.Transform": {},
            "plato.GravitySource": { "gm": 1000 }, "plato.GravityAffected": {},
            "plato.InitialOrbit": { "around": "star",
                                    "elements": { "semi_major_axis": 1000,
                                                  "eccentricity": 0.05,
                                                  "mean_anomaly": 1 } } } }
      ] } ] }
})";

/// The whole record of a run, and its hash at the end.
struct Recorded {
    std::string csv;
    u64 hash = 0;
};

Recorded record(ScenarioRun& run) {
    Recorded result{.csv = run.csv_header()};
    while (true) {
        if (run.due()) {
            auto row = run.csv_row();
            REQUIRE_MESSAGE(row, (row ? std::string() : row.error().message));
            result.csv += *row;
        }
        if (run.done()) {
            break;
        }
        run.step();
    }
    auto hash = run.hash();
    REQUIRE(hash);
    result.hash = *hash;
    return result;
}

std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> result;
    std::istringstream stream(text);
    for (std::string line; std::getline(stream, line);) {
        result.push_back(line);
    }
    return result;
}

} // namespace

TEST_CASE("scenarios: checks") {
    const Types t;
    const auto refused = [&](std::string_view fields) {
        return !reflect::from_json<ScenarioDef>(
            t.types, std::format(R"({{"$type": "plato.Scenario@1", {}}})", fields));
    };
    CHECK(!refused(R"("duration": 60)"));
    CHECK(refused(R"("duration": 0)"));
    CHECK(refused(R"("duration": -1)"));
    CHECK(refused(R"("duration": 61, "tick": 2)")); // not whole ticks
    CHECK(refused(R"("duration": 60, "tick": -1)"));
    CHECK(refused(R"("duration": 60, "tick": 2, "record": { "every": 3 }))"));
    CHECK(refused(R"("duration": 60, "record": { "bodies": [""] })"));
    CHECK(refused(R"("duration": 60, "world": { "time": -1 })"));
    CHECK(refused(R"("duration": 60, "nonsense": 1)"));
    const ScenarioDef normal = t.read(R"({"$type": "plato.Scenario@1", "duration": 1})");
    CHECK(normal.tick_length() == normal_tick);
}

TEST_CASE("initial orbits: centres of mass placed about their siblings, as they need") {
    const Types t;
    const ScenarioDef def = t.read(three_bodies);
    const auto run = t.start(def);
    const ecs::World& world = run->world();
    const ecs::Registry& registry = world.registry();
    const ecs::Entity star = *find_named(world, "star");
    const ecs::Entity planet = *find_named(world, "planet");
    const ecs::Entity moon = *find_named(world, "moon");
    CHECK(!registry.any_of<InitialOrbit>(planet));
    CHECK(!registry.any_of<InitialOrbit>(moon));

    const auto state = [&](ecs::Entity body) {
        return StateVector{.position = registry.get<ecs::Transform>(body).position,
                           .velocity = registry.get<GravityAffected>(body).velocity};
    };
    const auto minus = [](const StateVector& a, const StateVector& b) {
        return StateVector{.position = a.position - b.position,
                           .velocity = a.velocity - b.velocity};
    };
    // The planet and moon's centre of mass has the planet's orbit about the star (with the
    // gm of all three), and the moon its orbit about the planet.
    const StateVector pair{
        .position = (1000.0 * state(planet).position + 10.0 * state(moon).position) / 1010.0,
        .velocity = (1000.0 * state(planet).velocity + 10.0 * state(moon).velocity) / 1010.0};
    const auto planet_orbit = elements_of(minus(pair, state(star)), 1e6 + 1010.0);
    REQUIRE(planet_orbit);
    CHECK(planet_orbit->semi_major_axis == doctest::Approx(1000.0).epsilon(1e-12));
    CHECK(planet_orbit->eccentricity == doctest::Approx(0.05).epsilon(1e-12));
    CHECK(planet_orbit->mean_anomaly == doctest::Approx(1.0).epsilon(1e-12));
    const auto moon_orbit = elements_of(minus(state(moon), state(planet)), 1000.0 + 10.0);
    REQUIRE(moon_orbit);
    CHECK(moon_orbit->semi_major_axis == doctest::Approx(20.0).epsilon(1e-12));
    CHECK(moon_orbit->inclination == doctest::Approx(0.3).epsilon(1e-12));
    // A star with no initial orbit stays put, whatever goes round it.
    CHECK(state(star).position == dvec3(0.0));
    CHECK(state(star).velocity == dvec3(0.0));
    CHECK(run->time() == 50.0); // the world's own time
}

TEST_CASE("initial orbits: what cannot be placed is refused, and nothing is") {
    const Types t;
    const auto refusal = [&](std::string_view children) -> std::string {
        const ScenarioDef def = t.read(std::format(R"({{"$type": "plato.Scenario@1",
            "duration": 1, "world": {{ "entities": [ {{ "name": "system",
              "components": {{ "plato.Transform": {{}}, "plato.GravitySource": {{ "gm": 5 }} }},
              "children": [ {} ] }} ] }} }})",
                                                   children));
        auto run = ScenarioRun::start(def, {.components = &t.components});
        return run ? std::string() : run.error().message;
    };
    constexpr std::string_view orbit_a =
        R"("plato.InitialOrbit": { "around": "b", "elements": { "semi_major_axis": 2 } })";
    constexpr std::string_view orbit_b =
        R"("plato.InitialOrbit": { "around": "a", "elements": { "semi_major_axis": 2 } })";
    const std::string affected = R"("plato.Transform": {}, "plato.GravityAffected": {})";

    // About the parent, which has a gm: fine.
    CHECK(refusal(std::format(R"({{ "name": "a", "components": {{ {}, {} }} }})", affected,
                              R"("plato.InitialOrbit": { "elements": { "semi_major_axis": 2 } })"))
              .empty());
    CHECK(refusal(std::format(R"({{ "name": "a", "components": {{ {}, {} }} }},
                                 {{ "name": "b", "components": {{ {}, {} }} }})",
                              affected, orbit_a, affected, orbit_b))
              .find("circle") != std::string::npos);
    CHECK(
        refusal(std::format(R"({{ "name": "a", "components": {{ {}, {} }} }})", affected, orbit_a))
            .find("0 siblings named 'b'") != std::string::npos);
    CHECK(refusal(std::format(R"({{ "name": "a", "components": {{ {}, {} }} }},
                                 {{ "name": "b", "components": {{ "plato.Transform": {{}} }} }})",
                              affected, orbit_a))
              .find("nothing to go round") != std::string::npos);
    CHECK(
        refusal(std::format(R"({{ "name": "a", "components": {{ "plato.Transform": {{}}, {} }} }})",
                            R"("plato.InitialOrbit": { "elements": { "semi_major_axis": 2 } })"))
            .find("for its velocity") != std::string::npos);
}

TEST_CASE("a state in the world's axes: through frames, rails and parents that are not") {
    const Types t;
    // A planet on rails about a star, a frame; a craft coasting in it, inside a group
    // that is turned and moved but is not a frame.
    const ScenarioDef def = t.read(R"({"$type": "plato.Scenario@1", "duration": 1,
      "world": { "entities": [
        { "name": "star", "components": { "plato.Transform": { "position": [5, 0, 0] },
            "plato.ReferenceFrame": { "velocity": [0, 0, 2] },
            "plato.GravitySource": { "gm": 1e6, "radius": 1 } },
          "children": [
            { "name": "planet", "components": { "plato.Transform": {},
                "plato.ReferenceFrame": {}, "plato.GravitySource": { "gm": 100, "radius": 1 },
                "plato.Orbit": { "elements": { "semi_major_axis": 1000 } } },
              "children": [
                { "name": "group", "components": { "plato.Transform": {
                    "position": [0, 10, 0], "rotation": [0.7071067811865476, 0, 0.7071067811865476, 0] } },
                  "children": [
                    { "name": "craft", "components": { "plato.Transform": { "position": [3, 0, 0] },
                        "plato.Coast": { "velocity": [1, 0, 0] } } } ] } ] } ] } ] } })");
    const auto run = t.start(def);
    const ecs::World& world = run->world();
    const ecs::Entity planet = *find_named(world, "planet");
    const ecs::Entity craft = *find_named(world, "craft");
    const StateVector on_rails = state_of(OrbitalElements{.semi_major_axis = 1000.0}, 1e6 + 100.0);

    const StateVector planet_state = world_state(world, planet, run->time());
    CHECK(planet_state.position.x == doctest::Approx(5.0 + on_rails.position.x));
    CHECK(planet_state.velocity.z == doctest::Approx(2.0 + on_rails.velocity.z));
    // The group turns the craft's offset and velocity 90 degrees about y: +x becomes -z.
    const StateVector craft_state = world_state(world, craft, run->time());
    const dvec3 offset = craft_state.position - planet_state.position;
    CHECK(offset.x == doctest::Approx(0.0).epsilon(1e-9));
    CHECK(offset.y == doctest::Approx(10.0));
    CHECK(offset.z == doctest::Approx(-3.0));
    const dvec3 moving = craft_state.velocity - planet_state.velocity;
    CHECK(moving.z == doctest::Approx(-1.0));
}

TEST_CASE("a run records rows at its times, from its origin") {
    const Types t;
    const ScenarioDef def = t.read(three_bodies);
    const auto run = t.start(def);
    CHECK(run->ticks() == 400);
    const Recorded recorded = record(*run);
    const auto rows = lines(recorded.csv);
    REQUIRE(rows.size() == 1 + 21); // the header, then 0, 100, ..., 2000 s
    CHECK(rows[0] ==
          "time_s,planet.x_m,planet.y_m,planet.z_m,planet.vx_mps,planet.vy_mps,planet.vz_mps,"
          "moon.x_m,moon.y_m,moon.z_m,moon.vx_mps,moon.vy_mps,moon.vz_mps,"
          "system.energy_drift,system.momentum_drift,system.angular_momentum_drift");
    CHECK(rows[1].starts_with("50,"));
    CHECK(rows[21].starts_with("2050,"));
    // The planet stays near its orbit about the star, and the drift is small.
    std::vector<f64> values;
    std::istringstream last(rows[21]);
    for (std::string field; std::getline(last, field, ',');) {
        values.push_back(std::stod(field));
    }
    REQUIRE(values.size() == 16);
    const f64 distance = glm::length(dvec3(values[1], values[2], values[3]));
    CHECK(distance > 1000.0 * 0.9);
    CHECK(distance < 1000.0 * 1.1);
    CHECK(std::abs(values[13]) < 1e-6);
}

TEST_CASE("the same scenario gives the same bits: twice, with jobs, and at another tick") {
    const Types t;
    const ScenarioDef def = t.read(three_bodies);
    const Recorded once = record(*t.start(def));
    const Recorded again = record(*t.start(def));
    CHECK(again.csv == once.csv);
    CHECK(again.hash == once.hash);

    JobSystem jobs({.worker_threads = 3});
    const Recorded with_jobs = record(*t.start(def, &jobs));
    CHECK(with_jobs.csv == once.csv);
    CHECK(with_jobs.hash == once.hash);

    // Ticks of 1 s take the same 1 s steps (5 s ticks take 5, under warp_after): the same
    // state, bit for bit.
    ScenarioDef short_ticks = def;
    short_ticks.tick = 1.0;
    const Recorded fine = record(*t.start(short_ticks));
    CHECK(fine.hash == once.hash);
    CHECK(fine.csv == once.csv);

    // Anything else is another state.
    ScenarioDef other = def;
    other.duration = 1990.0;
    CHECK(record(*t.start(other)).hash != once.hash);
}

TEST_CASE("components a program does not know: skipped and named, unless they are plato's") {
    const Types t;
    const std::string world = R"({"$type": "plato.Scenario@1", "duration": 1,
      "world": { "entities": [ { "name": "rock", "components": { "plato.Transform": {},
        "sandbox.Model": { "mesh": "rock" }, "sandbox.Spin": {}, %s } } ] } })";
    const auto with = [&](std::string_view extra) {
        std::string text = world;
        text.replace(text.find("%s"), 2, extra);
        return t.read(text);
    };
    const ScenarioDef drawn = with(R"("sandbox.Traced": {})");
    CHECK(!ScenarioRun::start(drawn, {.components = &t.components})); // not asked to skip
    auto skipping = ScenarioRun::start(drawn, {.components = &t.components, .skip_unknown = true});
    REQUIRE(skipping);
    CHECK((*skipping)->skipped() ==
          std::vector<std::string>{"sandbox.Model", "sandbox.Spin", "sandbox.Traced"});
    CHECK((*skipping)->world().registry().all_of<ecs::Transform>(
        *find_named((*skipping)->world(), "rock")));

    auto unknown_plato = ScenarioRun::start(with(R"("plato.Nonsense": {})"),
                                            {.components = &t.components, .skip_unknown = true});
    REQUIRE(!unknown_plato);
    CHECK(unknown_plato.error().message.find("plato.Nonsense") != std::string::npos);
    auto harmless = ScenarioRun::start(
        with(R"("plato.Nonsense": {})"),
        {.components = &t.components, .skip_unknown = true, .harmless = {"plato.Nonsense"}});
    REQUIRE(harmless);
    CHECK((*harmless)->skipped() ==
          std::vector<std::string>{"plato.Nonsense", "sandbox.Model", "sandbox.Spin"});
}

TEST_CASE("record names: missing, repeated, or not a gravity system") {
    const Types t;
    const auto refusal = [&](std::string_view record) -> std::string {
        std::string text(three_bodies);
        const usize from = text.find("\"record\"");
        const usize to = text.find("\"world\"");
        text.replace(from, to - from, std::format(R"("record": {}, )", record));
        auto run = ScenarioRun::start(t.read(text), {.components = &t.components});
        return run ? std::string() : run.error().message;
    };
    CHECK(refusal(R"({ "bodies": ["planet"] })").empty());
    CHECK(refusal(R"({ "bodies": ["comet"] })").find("0 entities named 'comet'") !=
          std::string::npos);
    CHECK(refusal(R"({ "relative_to": "comet" })").find("record.relative_to") != std::string::npos);
    CHECK(refusal(R"({ "systems": ["planet"] })").find("not a gravity system") !=
          std::string::npos);
}

TEST_CASE("the Sun-Earth-Moon scenario: a year, as the sky has it") {
    const Types t;
    JobSystem jobs({.worker_threads = 1});
    auto assets = assets::AssetRegistry::create(
        {.types = &t.types, .jobs = &jobs, .root = PLATO_ASSET_ROOT, .hot_reload = false});
    REQUIRE(assets);
    const auto text =
        files::read_text(std::string(PLATO_ASSET_ROOT) + "/scenarios/sun_earth_moon.scenario.json");
    REQUIRE(text);
    const ScenarioDef def = t.read(*text);
    // As simrun runs it: the sandbox's models and trails skipped.
    auto started = ScenarioRun::start(
        def, {.components = &t.components, .assets = &*assets, .skip_unknown = true});
    REQUIRE_MESSAGE(started, (started ? std::string() : started.error().message));
    ScenarioRun& run = **started;
    CHECK(run.skipped() == std::vector<std::string>{"sandbox.Model", "sandbox.Traced"});
    const ecs::World& world = run.world();
    const ecs::Entity sun = *find_named(world, "Sun");
    const ecs::Entity earth = *find_named(world, "Earth");
    const ecs::Entity moon = *find_named(world, "Moon");

    f64 nearest = 1e300, furthest = 0.0, moon_nearest = 1e300, moon_furthest = 0.0;
    f64 turned = 0.0; // radians the Earth goes round the Sun
    const auto angle = [](const dvec3& p) { return std::atan2(-p.z, p.x); };
    f64 previous = 0.0;
    f64 worst_energy = 0.0;
    while (true) {
        const dvec3 sun_at = world_state(world, sun, run.time()).position;
        const dvec3 earth_at = world_state(world, earth, run.time()).position - sun_at;
        const dvec3 moon_at = world_state(world, moon, run.time()).position - sun_at;
        nearest = std::min(nearest, glm::length(earth_at));
        furthest = std::max(furthest, glm::length(earth_at));
        moon_nearest = std::min(moon_nearest, glm::length(moon_at - earth_at));
        moon_furthest = std::max(moon_furthest, glm::length(moon_at - earth_at));
        const f64 now = angle(earth_at);
        if (run.ticks_run() > 0) {
            turned += std::remainder(now - previous, 2.0 * std::numbers::pi);
        }
        previous = now;
        if (run.ticks_run() % 240 == 0) {
            const auto drift = run.drifts();
            REQUIRE(drift);
            worst_energy = std::max(worst_energy, std::abs((*drift)[0].energy));
        }
        if (run.done()) {
            break;
        }
        run.step();
    }
    MESSAGE(std::format("Earth {:.4e}..{:.4e} m, Moon {:.4e}..{:.4e} m from it, {:.6f} turns, "
                        "energy drift {:.2e}",
                        nearest, furthest, moon_nearest, moon_furthest,
                        turned / (2.0 * std::numbers::pi), worst_energy));
    // Perihelion 147.1 and aphelion 152.1 million km; round in a sidereal year, 365.256
    // days: 0.99998 turns in a Julian year (the Moon moves the Earth 5e-6 turns about).
    CHECK(nearest == doctest::Approx(1.471e11).epsilon(1e-3));
    CHECK(furthest == doctest::Approx(1.521e11).epsilon(1e-3));
    CHECK(turned / (2.0 * std::numbers::pi) == doctest::Approx(365.25 / 365.25636).epsilon(2e-5));
    // The Moon: 363 000 to 406 000 km about the Earth alone. Its elements are average ones
    // taken as the exact state of one moment, and the Sun's pull swings it wider than the
    // real Moon's 356 000 to 407 000 km.
    CHECK(moon_nearest > 3.4e8);
    CHECK(moon_furthest < 4.3e8);
    CHECK(worst_energy < 1e-10);
}
