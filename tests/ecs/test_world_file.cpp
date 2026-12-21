// World files and prefabs: spawning, all-or-nothing failure, schema migration, saving,
// round trips, and a simulation that carries on identically after a save and a load.
#include <plato/core/file.hpp>
#include <plato/core/jobs.hpp>
#include <plato/ecs/commands.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

using namespace plato;
using namespace plato::ecs;
namespace fs = std::filesystem;

// Named, not anonymous: glaze cannot name the members of an unnamed namespace's types on MSVC.
namespace world_file_tests {

struct Velocity {
    dvec3 linear{};
};

/// Version 2: version 1 called "rate" "speed".
struct Spin {
    f64 rate = 0.0;
};

struct Health {
    f64 value = 100.0;

    [[nodiscard]] Result<> validate() const {
        if (!(value >= 0.0)) {
            return fail(ErrorCode::InvalidData, "health must not be negative");
        }
        return {};
    }
};

struct Frozen {}; // a tag: no data

Result<> spin_v1_to_v2(reflect::Json& document) {
    reflect::rename_field(document, "speed", "rate");
    return {};
}

struct Fixture {
    reflect::TypeRegistry types;
    ComponentTypes components{types};

    Fixture() {
        REQUIRE(register_types(types));
        REQUIRE(types.add<Velocity>("test.Velocity"));
        REQUIRE(types.add<Spin>("test.Spin", 2));
        REQUIRE(types.add_migration<Spin>(1, spin_v1_to_v2));
        REQUIRE(types.add<Health>("test.Health"));
        REQUIRE(types.add<Frozen>("test.Frozen"));
        REQUIRE(components.add<Transform>());
        REQUIRE(components.add<Velocity>());
        REQUIRE(components.add<Spin>());
        REQUIRE(components.add<Health>());
        REQUIRE(components.add<Frozen>());
    }

    [[nodiscard]] SpawnContext context(assets::AssetRegistry* assets = nullptr) const {
        return {.components = &components, .assets = assets};
    }

    [[nodiscard]] WorldDef parse(std::string_view text) const {
        auto def = reflect::from_json<WorldDef>(types, text);
        if (!def) {
            FAIL(def.error().message);
        }
        return std::move(*def);
    }

    [[nodiscard]] std::string save(const World& world) const {
        auto def = save_world(world, components);
        REQUIRE(def);
        auto text = reflect::to_json(types, *def);
        REQUIRE(text);
        return std::move(*text);
    }

    /// Spawns the text into a new world.
    [[nodiscard]] World load(std::string_view text) const {
        World world;
        auto spawned = spawn_world(world, parse(text), context());
        if (!spawned) {
            FAIL(spawned.error().message);
        }
        return world;
    }
};

constexpr std::string_view scene = R"json({
  "$type": "plato.World@1",
  "$id": "test.scene",
  "entities": [
    { "name": "ship",
      "components": {
        "plato.Transform": { "position": [0, -6, 0] },
        "test.Velocity": { "linear": [1, 0, 0] },
        "test.Health": { "value": 80 } },
      "children": [
        { "name": "pod", "components": { "plato.Transform": { "position": [1, 0, 0] } } },
        { "name": "pod", "components": { "plato.Transform": { "position": [-1, 0, 0] } } }
      ] },
    { "name": "cube",
      "components": { "plato.Transform": { "scale": [2, 2, 2] }, "test.Spin": { "rate": 0.5 },
                      "test.Frozen": {} },
      "children": [
        { "name": "moon",
          "components": { "plato.Transform": { "position": [3, 0, 0] } },
          "children": [ { "name": "satellite",
                          "components": { "plato.Transform": { "position": [1, 0, 0] } } } ] }
      ] },
    { "components": { "test.Health": {} } }
  ]
})json";

Entity find_named(const World& world, std::string_view name) {
    for (auto [entity, entity_name] : world.registry().view<Name>().each()) {
        if (entity_name.value == name) {
            return entity;
        }
    }
    return null_entity;
}

class TempDir {
public:
    TempDir()
        : path_(fs::temp_directory_path() / std::format("plato-worlds-{}", Uuid::generate())) {
        fs::create_directories(path_);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir() {
        std::error_code error;
        fs::remove_all(path_, error);
    }
    [[nodiscard]] const fs::path& path() const noexcept { return path_; }
    void write(const fs::path& relative, std::string_view text) const {
        REQUIRE(files::write_text(path_ / relative, text));
    }

private:
    fs::path path_;
};

// A small simulation for the determinism test: things orbit the origin on springs and
// spin, so every tick depends on the last.
void integrate(World& world, const SystemContext& context) {
    for (auto [entity, transform, velocity] : world.registry().view<Transform, Velocity>().each()) {
        velocity.linear -= transform.position * context.dt;
        transform.position += velocity.linear * context.dt;
    }
}
void spin(World& world, const SystemContext& context) {
    for (auto [entity, transform, rate] : world.registry().view<Transform, Spin>().each()) {
        transform.rotation = glm::normalize(
            glm::angleAxis(rate.rate * context.dt, dvec3(0.0, 1.0, 0.0)) * transform.rotation);
    }
}

/// With a job system, "Store previous transforms" and "Integrate" share a stage.
Schedule make_schedule(JobSystem* jobs = nullptr) {
    Schedule schedule;
    schedule.set_jobs(jobs);
    add_transform_systems(schedule);
    REQUIRE(
        schedule.add(Phase::Sim, "Integrate", integrate, Access().write<Velocity, Transform>()));
    REQUIRE(schedule.add(Phase::Sim, "Spin", spin, Access().read<Spin>().write<Transform>()));
    return schedule;
}

void run_ticks(Schedule& schedule, World& world, u64 first, u64 count) {
    constexpr f64 dt = 1.0 / 60.0;
    for (u64 tick = first; tick < first + count; ++tick) {
        const SystemContext context{.dt = dt, .time = static_cast<f64>(tick) * dt, .tick = tick};
        schedule.run(Phase::Sim, world, context);
        schedule.run(Phase::PostSim, world, context);
    }
}

} // namespace world_file_tests

using namespace world_file_tests;

TEST_CASE("A world file spawns named entities, nested, placed where they stand") {
    const Fixture fixture;
    const World world = fixture.load(scene);
    const Registry& registry = world.registry();
    CHECK(world.size() == 7);

    const Entity ship = find_named(world, "ship");
    const Entity satellite = find_named(world, "satellite");
    REQUIRE(ship != null_entity);
    REQUIRE(satellite != null_entity);
    CHECK(registry.get<Health>(ship).value == 80.0);
    CHECK(registry.get<Velocity>(ship).linear == dvec3(1.0, 0.0, 0.0));
    CHECK(registry.get<Hierarchy>(ship).children == 2);
    CHECK(registry.all_of<Frozen>(find_named(world, "cube")));

    // satellite = cube (scale 2) * moon (+3 x) * satellite (+1 x): 2 * (3 + 1) = 8.
    const Entity moon = parent_of(registry, satellite);
    CHECK(registry.get<Name>(moon).value == "moon");
    CHECK(registry.get<WorldTransform>(satellite).value.position == dvec3(8.0, 0.0, 0.0));
    // Settled: nothing to interpolate from on the first frame.
    CHECK(registry.get<PreviousWorldTransform>(satellite).value.position == dvec3(8.0, 0.0, 0.0));

    // The unnamed entity got Health's defaults.
    usize unnamed = 0;
    for (auto [entity, health] : registry.view<Health>(entt::exclude<Name>).each()) {
        CHECK(health.value == 100.0);
        ++unnamed;
    }
    CHECK(unnamed == 1);
}

TEST_CASE("Saving and loading again gives the same file") {
    const Fixture fixture;
    const World first = fixture.load(scene);
    const std::string saved = fixture.save(first);
    // Every component in full, the types it used, and names in place.
    CHECK(saved.contains(R"("test.Spin": 2)"));
    CHECK(saved.contains(R"("name": "satellite")"));
    CHECK(saved.contains(R"("rotation": [1, 0, 0, 0])"));

    const World second = fixture.load(saved);
    CHECK(fixture.save(second) == saved);

    // Into a world used before: the order holds there too.
    World reused = fixture.load(scene);
    reused.clear();
    REQUIRE(spawn_world(reused, fixture.parse(saved), fixture.context()));
    CHECK(fixture.save(reused) == saved);
}

TEST_CASE("A world file holds the time it is the state at") {
    const Fixture fixture;
    WorldDef def = fixture.parse(scene);
    CHECK(def.time == 0.0); // a file that does not say
    def.time = 12345.678;
    const auto text = reflect::to_json(fixture.types, def);
    REQUIRE(text);
    CHECK(fixture.parse(*text).time == def.time);
    def.time = -1.0;
    CHECK_FALSE(def.validate());
}

TEST_CASE("Spawning is all or nothing, and the error names the entity") {
    const Fixture fixture;
    World world;
    const Entity existing = world.create();

    const auto fails_with = [&](std::string_view components, std::string_view expected) {
        const std::string text = std::format(
            R"json({{"$type": "plato.World@1", "entities": [
                 {{"name": "a", "components": {{"plato.Transform": {{}}}}}},
                 {{"name": "b", "children": [ {{"name": "c", "components": {}}} ]}} ]}})json",
            components);
        auto spawned = spawn_world(world, fixture.parse(text), fixture.context());
        REQUIRE_FALSE(spawned);
        INFO(spawned.error().message);
        CHECK(spawned.error().message.contains(expected));
        CHECK(world.size() == 1); // only the entity that was there before
        CHECK(world.alive(existing));
    };
    fails_with(R"({"test.Nope": {}})", "b/c: unknown component type 'test.Nope'");
    fails_with(R"({"test.Health": {"valu": 1}})", "b/c: test.Health");
    fails_with(R"({"test.Health": {"value": -1}})", "health must not be negative");
    fails_with(R"({"plato.Transform": {"position": [1, 2]}})", "b/c: plato.Transform");
}

TEST_CASE("A program can skip the components it does not know, if it chooses") {
    const Fixture fixture;
    const WorldDef def = fixture.parse(R"json({"$type": "plato.World@1", "entities": [
        {"name": "a", "components": {"plato.Transform": {}, "other.Model": {"mesh": 3},
                                     "other.Glow": {}}}]})json");
    std::vector<std::string> asked;
    SpawnContext context = fixture.context();
    context.skip_unknown = [&](std::string_view type) {
        asked.emplace_back(type);
        return type != "other.Glow";
    };
    World world;
    auto refused = spawn_world(world, def, context);
    REQUIRE_FALSE(refused); // other.Glow is not skipped
    CHECK(refused.error().message.contains("unknown component type 'other.Glow'"));
    CHECK(world.size() == 0);
    CHECK(asked == std::vector<std::string>{"other.Glow"}); // in name order; it stopped there

    asked.clear();
    context.skip_unknown = [&](std::string_view type) {
        asked.emplace_back(type);
        return true;
    };
    REQUIRE(spawn_world(world, def, context));
    CHECK(world.registry().all_of<Transform>(find_named(world, "a")));
    CHECK(asked == std::vector<std::string>{"other.Glow", "other.Model"}); // known: not asked
}

TEST_CASE("Components written at an older version are migrated") {
    const Fixture fixture;
    const World world = fixture.load(R"json({
      "$type": "plato.World@1",
      "types": { "test.Spin": 1 },
      "entities": [ { "name": "old", "components": { "test.Spin": { "speed": 2.5 } } } ]
    })json");
    CHECK(world.registry().get<Spin>(find_named(world, "old")).rate == 2.5);

    auto future = reflect::from_json<WorldDef>(
        fixture.types, R"({"$type": "plato.World@1", "types": {"test.Spin": 3}, "entities": [
                            {"components": {"test.Spin": {}}}]})");
    REQUIRE(future);
    World other;
    auto spawned = spawn_world(other, *future, fixture.context());
    REQUIRE_FALSE(spawned);
    CHECK(spawned.error().message.contains("version 3"));
    CHECK(other.size() == 0);
}

TEST_CASE("Prefabs: instances, overrides, nesting and loops") {
    const Fixture fixture;
    const TempDir dir;
    dir.write("pod.prefab.json", R"json({
      "$type": "plato.Prefab@1", "$id": "test.pod",
      "root": { "name": "pod",
                "components": { "plato.Transform": { "scale": [0.5, 0.5, 0.5] },
                                "test.Health": { "value": 10 } },
                "children": [ { "name": "light", "components": { "plato.Transform": {} } } ] }
    })json");
    dir.write("ship.prefab.json", R"json({
      "$type": "plato.Prefab@1", "$id": "test.ship",
      "root": { "name": "ship", "components": { "plato.Transform": {} },
                "children": [ { "prefab": "test.pod",
                                "components": { "plato.Transform": { "position": [1, 0, 0] } } },
                              { "prefab": "test.pod",
                                "components": { "plato.Transform": { "position": [-1, 0, 0] } } } ] }
    })json");
    dir.write("loop.prefab.json", R"json({
      "$type": "plato.Prefab@1", "$id": "test.loop",
      "root": { "children": [ { "prefab": "test.loop" } ] }
    })json");
    JobSystem jobs({.worker_threads = 1});
    auto assets =
        assets::AssetRegistry::create({.types = &fixture.types, .jobs = &jobs, .root = dir.path()});
    REQUIRE(assets);
    CHECK(assets->issues().empty());
    const SpawnContext context = fixture.context(&*assets);

    SUBCASE("an instance gets the prefab's components and children, then its own") {
        World world;
        auto def = fixture.parse(R"json({"$type": "plato.World@1", "entities": [
            { "prefab": "test.pod", "name": "front pod",
              "components": { "test.Health": { "value": 50 }, "test.Frozen": {} },
              "children": [ { "name": "antenna" } ] } ]})json");
        auto spawned = spawn_world(world, def, context);
        REQUIRE(spawned);
        const Registry& registry = world.registry();
        const Entity pod = spawned->front();
        CHECK(registry.get<Name>(pod).value == "front pod");     // its own name wins
        CHECK(registry.get<Health>(pod).value == 50.0);          // overridden
        CHECK(registry.get<Transform>(pod).scale == dvec3(0.5)); // from the prefab
        CHECK(registry.all_of<Frozen>(pod));                     // added
        std::vector<std::string> names;
        for (const Entity child : children(registry, pod)) {
            names.push_back(registry.get<Name>(child).value);
        }
        CHECK(names == std::vector<std::string>{"light", "antenna"});
    }

    SUBCASE("prefabs inside prefabs, spawned under a parent") {
        World world;
        const Entity dock = world.create();
        world.registry().emplace<Transform>(dock, Transform{.position = dvec3(0.0, 10.0, 0.0)});
        auto prefab = assets->load_now<PrefabDef>("test.ship");
        REQUIRE(prefab);
        auto ship = spawn_prefab(world, **prefab, context, dock);
        REQUIRE(ship);
        CHECK(parent_of(world.registry(), *ship) == dock);
        CHECK(world.size() == 1 + 1 + 2 * 2); // dock, ship, two pods with a light each
        const Entity first_pod = world.registry().get<Hierarchy>(*ship).first_child;
        CHECK(world.registry().get<WorldTransform>(first_pod).value.position ==
              dvec3(1.0, 10.0, 0.0));
    }

    SUBCASE("a prefab that uses itself stops at the depth limit, leaving nothing") {
        World world;
        auto def = fixture.parse(
            R"json({"$type": "plato.World@1", "entities": [ { "prefab": "test.loop" } ]})json");
        auto spawned = spawn_world(world, def, context);
        REQUIRE_FALSE(spawned);
        CHECK(spawned.error().message.contains("nested more than"));
        CHECK(world.size() == 0);
    }

    SUBCASE("an unknown prefab, or none to look in") {
        World world;
        auto def = fixture.parse(
            R"json({"$type": "plato.World@1", "entities": [ { "prefab": "test.nope" } ]})json");
        CHECK_FALSE(spawn_world(world, def, context));
        auto without = spawn_world(world, fixture.parse(R"json({"$type": "plato.World@1",
            "entities": [ { "prefab": "test.pod" } ]})json"),
                                   fixture.context());
        REQUIRE_FALSE(without);
        CHECK(without.error().message.contains("no asset registry"));
        CHECK(world.size() == 0);
    }
}

TEST_CASE("A world saved mid-run carries on exactly as if it never stopped") {
    const Fixture fixture;
    constexpr std::string_view orbiters = R"json({"$type": "plato.World@1", "entities": [
        { "components": { "plato.Transform": { "position": [3, 0, 0] },
                          "test.Velocity": { "linear": [0, 0.7, 0.1] }, "test.Spin": { "rate": 1.3 } },
          "children": [ { "components": { "plato.Transform": { "position": [0, 1, 0] },
                                          "test.Velocity": { "linear": [0.2, 0, 0] } } } ] },
        { "components": { "plato.Transform": { "position": [-1, 2, 0.5] },
                          "test.Velocity": { "linear": [0.3, -0.1, 0] } } } ]})json";

    Schedule straight = make_schedule();
    World continuous = fixture.load(orbiters);
    run_ticks(straight, continuous, 0, 500);

    Schedule split = make_schedule();
    World before = fixture.load(orbiters);
    run_ticks(split, before, 0, 200);
    const std::string midway = fixture.save(before);
    World after = fixture.load(midway);
    run_ticks(split, after, 200, 300);

    CHECK(fixture.save(after) == fixture.save(continuous)); // bit for bit: doubles round-trip
    CHECK(fixture.save(after) != midway);
}

TEST_CASE("Running systems in parallel changes nothing") {
    const Fixture fixture;
    constexpr std::string_view orbiters = R"json({"$type": "plato.World@1", "entities": [
        { "components": { "plato.Transform": { "position": [3, 0, 0] },
                          "test.Velocity": { "linear": [0, 0.7, 0.1] }, "test.Spin": { "rate": 1.3 } },
          "children": [ { "components": { "plato.Transform": { "position": [0, 1, 0] },
                                          "test.Velocity": { "linear": [0.2, 0, 0] } } } ] },
        { "components": { "plato.Transform": { "position": [-1, 2, 0.5] },
                          "test.Velocity": { "linear": [0.3, -0.1, 0] } } } ]})json";

    Schedule sequential = make_schedule();
    World alone = fixture.load(orbiters);
    run_ticks(sequential, alone, 0, 300);

    JobSystem jobs({.worker_threads = 3});
    Schedule parallel = make_schedule(&jobs);
    CHECK(parallel.stage_count(Phase::Sim) == 2);
    World together = fixture.load(orbiters);
    run_ticks(parallel, together, 0, 300);

    CHECK(fixture.save(together) == fixture.save(alone));
}
