// Collision (ADR 0029): voxel bodies, built from their chunks and rebuilt as they are
// edited, and the impacts bodies report when they meet.
#include <plato/core/time.hpp>
#include <plato/ecs/events.hpp>
#include <plato/voxel/boxes.hpp>
#include <plato/voxel/generator.hpp>
#include <plato/voxel/volume.hpp>
#include <plato/voxel/voxel_body.hpp>

#include <format>
#include <memory>
#include <string>
#include <vector>

#include "physics_fixture.hpp"

using namespace physics_tests;

namespace {

/// Voxels `size` metres across, solid (type 1) from `min` to `max` (voxels, inclusive).
std::shared_ptr<voxel::VoxelVolume> block(f64 size, ivec3 min, ivec3 max) {
    auto volume = std::make_shared<voxel::VoxelVolume>(size);
    volume->fill_box(min, max, 1);
    return volume;
}

void give_voxels(Fixture& f, std::string_view name,
                 std::shared_ptr<const voxel::VoxelVolume> volume) {
    f.world.registry().emplace_or_replace<VoxelCollider>(f.named(name),
                                                         VoxelCollider{std::move(volume)});
}

/// A body of definition `def`, its transform scaled by `scale`.
std::string scaled(std::string_view name, std::string_view def, const dvec3& position,
                   const dvec3& scale) {
    return std::format(R"({{"name": "{}", "components": {{
        "plato.Transform": {{"position": [{}, {}, {}], "scale": [{}, {}, {}]}},
        "plato.RigidBody": {{"def": "{}"}}}}}})",
                       name, position.x, position.y, position.z, scale.x, scale.y, scale.z, def);
}

/// A point mass far below the origin: about `g` m/s^2 downwards near it.
std::string gravity_below(f64 g) {
    constexpr f64 depth = 1e5;
    return std::format(R"({{"name": "below", "components": {{
        "plato.Transform": {{"position": [0, {}, 0]}},
        "plato.GravitySource": {{"gm": {}}}}}}})",
                       -depth, g * depth * depth);
}

/// Steps `ticks` ticks, gathering the impacts they report.
std::vector<Impact> run(Fixture& f, u32 ticks) {
    std::vector<Impact> impacts;
    for (u32 i = 0; i < ticks; ++i) {
        f.step();
        const auto latest = f.physics().impacts();
        impacts.insert(impacts.end(), latest.begin(), latest.end());
    }
    return impacts;
}

} // namespace

TEST_CASE("a voxel body is solid where its voxels are, stretched by its scale") {
    Fixture f;
    // A slab of voxels 0.5 m across, one voxel thick, its scale doubling its height: the
    // top is 2 m up, not 0.5 or 1.
    f.load(scaled("floor", "test.rock", dvec3(0.0), dvec3(1, 4, 1)) + "," +
           entity("crate", "test.crate", dvec3(0, 5, 0), dvec3(0, -2, 0)));
    CHECK(f.physics().refusal(f.named("floor")).contains("no voxels"));
    give_voxels(f, "floor", block(0.5, ivec3(-8, 0, -8), ivec3(7, 0, 7)));

    ecs::EventCursor cursor;
    usize events = 0;
    std::vector<Impact> impacts;
    for (int i = 0; i < 180; ++i) {
        f.step();
        const auto latest = f.physics().impacts();
        impacts.insert(impacts.end(), latest.begin(), latest.end());
        for ([[maybe_unused]] const Impact& each : ecs::events<Impact>(f.world).read(cursor)) {
            ++events;
        }
    }
    CHECK(f.physics().refusal(f.named("floor")) == "");
    CHECK(f.transform("crate").position.y == doctest::Approx(2.5).epsilon(0.01));
    CHECK(glm::length(f.rigid("crate").velocity) < 0.05);

    // One impact, at 2 m/s: a 1000 kg crate on an unmoving floor carries (1/2) m v^2.
    REQUIRE(impacts.size() == 1);
    CHECK(events == 1);
    const Impact& hit = impacts.front();
    CHECK(hit.a == f.named("floor"));
    CHECK(hit.b == f.named("crate"));
    CHECK(hit.frame == ecs::null_entity);
    CHECK(hit.speed == doctest::Approx(2.0).epsilon(1e-5));
    CHECK(hit.energy == doctest::Approx(2000.0).epsilon(1e-4));
    CHECK(hit.normal.y == doctest::Approx(1.0).epsilon(1e-5)); // from the floor to the crate
    CHECK(hit.point.y == doctest::Approx(2.0).epsilon(0.02));
    CHECK(std::abs(hit.point.x) < 1e-3);
    CHECK(std::abs(hit.point.z) < 1e-3);
    MESSAGE("impact at ", hit.speed, " m/s, ", hit.energy, " J, y ", hit.point.y);

    // Resting there reports nothing more.
    CHECK(run(f, 120).empty());
}

TEST_CASE("carving a voxel body rebuilds it, and wakes what rested on it") {
    Fixture f;
    f.load(gravity_below(10.0) + "," + entity("floor", "test.rock", dvec3(0.0)) + "," +
           entity("middle", "test.crate", dvec3(0, 0.5, 0)) + "," +
           entity("aside", "test.crate", dvec3(4, 0.5, 4)));
    // A floor 16 m wide and 1 m thick, its top at 0, across four chunks.
    const auto floor = block(0.5, ivec3(-16, -2, -16), ivec3(15, -1, 15));
    give_voxels(f, "floor", floor);
    f.step(240);
    REQUIRE(f.physics().stats().awake == 0); // both crates asleep on the floor
    const f64 resting = f.transform("aside").position.y;
    CHECK(resting == doctest::Approx(0.5).epsilon(0.02));
    CHECK(f.transform("middle").position.y == doctest::Approx(resting));

    // A hole 2 m wide under the middle crate: it falls through; the other stays put.
    CHECK(floor->fill_box(ivec3(-2, -2, -2), ivec3(1, -1, 1), voxel::empty_voxel) == 32);
    f.step(60);
    CHECK(f.transform("middle").position.y < -3.0);
    CHECK(f.transform("aside").position.y == doctest::Approx(resting).epsilon(1e-4));
}

TEST_CASE("a dynamic voxel body weighs its voxels; carving lightens it where it is") {
    Fixture f;
    f.load(entity("boulder", "test.boulder", dvec3(5, 0, 0)));
    // A cube 2 m across at 2000 kg/m^3, its first corner at the entity.
    const auto voxels = block(0.5, ivec3(0), ivec3(3));
    give_voxels(f, "boulder", voxels);
    f.step();
    auto mass = f.physics().mass_of(f.named("boulder"));
    REQUIRE(mass);
    CHECK(mass->mass == doctest::Approx(16000.0).epsilon(1e-6));
    CHECK(glm::length(mass->center_of_mass - dvec3(6, 1, 1)) < 1e-5);
    CHECK(mass->inertia[0][0] == doctest::Approx(16000.0 * 8.0 / 12.0).epsilon(1e-5));

    // Half carved away: half the mass, its centre 0.5 m over, the body where it was.
    voxels->fill_box(ivec3(0), ivec3(1, 3, 3), voxel::empty_voxel);
    f.step();
    mass = f.physics().mass_of(f.named("boulder"));
    REQUIRE(mass);
    CHECK(mass->mass == doctest::Approx(8000.0).epsilon(1e-6));
    CHECK(glm::length(mass->center_of_mass - dvec3(6.5, 1, 1)) < 1e-5);
    CHECK(mass->inertia[0][0] == doctest::Approx(8000.0 * 8.0 / 12.0).epsilon(1e-5));
    CHECK(mass->inertia[1][1] == doctest::Approx(8000.0 * 5.0 / 12.0).epsilon(1e-5));
    CHECK(glm::length(f.transform("boulder").position - dvec3(5, 0, 0)) < 1e-5);
    CHECK(glm::length(f.rigid("boulder").velocity) < 1e-6);
}

TEST_CASE("impacts: once per pair, at the speed they closed, with the energy it carried") {
    Fixture f;
    // Equal balls head on: they close at 3 m/s; their effective mass is half of one.
    f.load(entity("left", "test.ball", dvec3(-2, 0, 0), dvec3(1.5, 0, 0)) + "," +
           entity("right", "test.ball", dvec3(2, 0, 0), dvec3(-1.5, 0, 0)));
    const f64 m = f.physics().mass_of(f.named("left"))->mass;
    const auto impacts = run(f, 120);
    REQUIRE(impacts.size() == 1); // elastic: they part, and do not meet again
    const Impact& hit = impacts.front();
    CHECK(hit.a == f.named("left"));
    CHECK(hit.b == f.named("right"));
    CHECK(hit.speed == doctest::Approx(3.0).epsilon(1e-5));
    CHECK(hit.energy == doctest::Approx(0.5 * (m / 2.0) * 9.0).epsilon(1e-4));
    CHECK(hit.normal.x == doctest::Approx(1.0).epsilon(1e-5));
    CHECK(std::abs(hit.point.x) < 1e-4);
    CHECK(f.rigid("left").velocity.x == doctest::Approx(-1.5).epsilon(1e-4));
}

TEST_CASE("what a voxel body cannot be is named; emptied, it waits for voxels") {
    Fixture f;
    f.load(entity("heavy", "test.heavy", dvec3(0.0)) + "," +
           entity("crafty", "test.boulder", dvec3(10, 0, 0), dvec3(0.0), dvec3(0.0),
                  R"(, "plato.Craft": {"def": "test.crafts.rocket"})") +
           "," + entity("hollow", "test.boulder", dvec3(20, 0, 0)));
    give_voxels(f, "heavy", block(0.5, ivec3(0), ivec3(1)));
    give_voxels(f, "crafty", block(0.5, ivec3(0), ivec3(1)));
    const auto hollow = std::make_shared<voxel::VoxelVolume>(0.5);
    give_voxels(f, "hollow", hollow);
    f.step();
    CHECK(f.physics().refusal(f.named("heavy")).contains("weigh themselves"));
    CHECK(f.physics().refusal(f.named("crafty")).contains("cannot be a craft"));
    CHECK(f.physics().refusal(f.named("hollow")) == "it has no solid voxels");
    CHECK(f.physics().stats().bodies == 0);

    // Voxels come: it is simulated. All carved away: it waits again.
    hollow->fill_box(ivec3(0), ivec3(1), 2);
    f.step();
    CHECK(f.physics().refusal(f.named("hollow")) == "");
    CHECK(f.physics().stats().bodies == 1);
    CHECK(f.physics().mass_of(f.named("hollow"))->mass == doctest::Approx(2000.0));
    hollow->fill_box(ivec3(0), ivec3(1), voxel::empty_voxel);
    f.step();
    CHECK(f.physics().refusal(f.named("hollow")) == "it has no solid voxels");
    CHECK(f.physics().stats().bodies == 0);

    // Other voxels altogether: built afresh.
    give_voxels(f, "hollow", block(1.0, ivec3(0), ivec3(0)));
    f.step();
    CHECK(f.physics().refusal(f.named("hollow")) == "");
    CHECK(f.physics().mass_of(f.named("hollow"))->mass == doctest::Approx(2000.0));
}

TEST_CASE("impacts on voxels are the same every run, with jobs or without") {
    const auto impacts_of = [](JobSystem* jobs) {
        Fixture f;
        f.jobs = jobs;
        f.load(gravity_below(10.0) + "," + entity("floor", "test.rock", dvec3(0, -3, 0)) + "," +
               pile_up());
        give_voxels(f, "floor", block(0.5, ivec3(-12, -2, -12), ivec3(11, -1, 11)));
        auto impacts = run(f, 180);
        return std::pair(impacts, state_of(f.world));
    };
    const auto once = impacts_of(nullptr);
    MESSAGE(once.first.size(), " impacts");
    CHECK(once.first.size() > 30);
    JobSystem jobs({.worker_threads = 3});
    const auto again = impacts_of(&jobs);
    REQUIRE(again.first.size() == once.first.size());
    for (usize i = 0; i < once.first.size(); ++i) {
        const Impact& x = once.first[i];
        const Impact& y = again.first[i];
        CHECK((x.a == y.a && x.b == y.b && x.point == y.point && x.normal == y.normal &&
               x.speed == y.speed && x.energy == y.energy));
    }
    CHECK(again.second == once.second);
}

TEST_CASE("an asteroid's collider: how many boxes, and how long it takes to build") {
    voxel::VoxelBodyDef def;
    def.voxel_size = 0.25;
    def.radius = 8.0;
    def.seed = 7;
    def.frequency = 0.18;
    def.roughness = 0.3;
    def.crust_depth = 0.6;
    def.types = {{.name = "regolith", .color = vec3(0.5F), .strength = 1e5},
                 {.name = "rock", .color = vec3(0.3F), .strength = 1e6}};
    def.surface = "regolith";
    def.interior = "rock";
    auto generated = voxel::generate_volume(def, nullptr);
    REQUIRE(generated);
    const auto volume = std::make_shared<voxel::VoxelVolume>(std::move(*generated));
    usize boxes = 0;
    for (const auto& [chunk, entry] : volume->chunks()) {
        boxes += voxel::solid_boxes(entry.chunk).size();
    }

    Fixture f;
    f.load(entity("asteroid", "test.rock", dvec3(0.0)) + "," +
           entity("crate", "test.crate", dvec3(0, 0, 30), dvec3(0, 0, -5)));
    give_voxels(f, "asteroid", volume);
    Stopwatch timer;
    f.physics().sync(f.world);
    const f64 build_ms = timer.elapsed_seconds() * 1000.0;
    CHECK(f.physics().refusal(f.named("asteroid")) == "");
    // A carve the size of the sandbox's brush, on the surface: one to eight chunks.
    volume->fill_sphere(dvec3(0, 0, 30), 6.0, voxel::empty_voxel);
    timer.reset();
    f.physics().sync(f.world);
    const f64 edit_ms = timer.elapsed_seconds() * 1000.0;
    MESSAGE(volume->chunk_count(), " chunks, ", volume->solid_count(), " solid voxels in ", boxes,
            " boxes; built in ", build_ms, " ms, a carve rebuilt in ", edit_ms, " ms");
    CHECK(boxes * 10 < volume->solid_count());

    // The crate is stopped at its surface: 8 m out, give or take the noise's 30%, and its
    // own half-diagonal at most. With no gravity to hold it there, a glancing blow on the
    // rough surface may leave it sliding or drifting off, but no longer heading in.
    f.step(600);
    const f64 distance = glm::length(f.transform("crate").position);
    CHECK(distance > 8.0 * 0.7);
    CHECK(distance < 8.0 * 1.3 + 0.9);
    CHECK(f.rigid("crate").velocity.z > -1.0);
}
