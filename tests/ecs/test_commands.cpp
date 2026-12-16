// The command buffer: order, entities destroyed in the meantime, commands that queue
// commands, and the schedule applying them between systems.
#include <plato/ecs/commands.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/schedule.hpp>

#include <doctest/doctest.h>

#include <vector>

using namespace plato;
using namespace plato::ecs;

namespace {

struct Health {
    int value = 0;
};
struct Tagged {};
struct Log {
    std::vector<int> order;
};
struct TagCount {
    usize seen = 0;
};

void tag_and_cull(World& world, const SystemContext& context) {
    // Adding a component to, and destroying, the entities being iterated: only safe
    // because both wait until the system is done.
    for (auto [entity, health] : world.registry().view<Health>().each()) {
        if (health.value <= 0) {
            context.commands().destroy(entity);
        } else {
            context.commands().emplace<Tagged>(entity);
        }
    }
}

void count_tags(World& world, const SystemContext&) {
    world.resources().get<TagCount>().seen = world.registry().view<Tagged>().size();
}

} // namespace

TEST_CASE("Commands run in order, and skip entities destroyed meanwhile") {
    World world;
    const Entity a = world.create();
    const Entity b = world.create();
    Commands& commands = world.commands();
    world.resources().emplace<Log>();

    commands.emplace<Health>(a, Health{.value = 1});
    commands.emplace<Health>(a, Health{.value = 2}); // replaces
    commands.destroy(b);
    commands.emplace<Health>(b, Health{.value = 3}); // b is gone by now: skipped
    commands.set_parent(b, a);                       // skipped too
    commands.push([](World& w) { w.resources().get<Log>().order.push_back(1); });
    CHECK(commands.size() == 6);
    CHECK(world.registry().all_of<Health>(a) == false); // nothing happens until applied

    commands.apply(world);
    CHECK(commands.empty());
    CHECK(world.registry().get<Health>(a).value == 2);
    CHECK_FALSE(world.alive(b));
    CHECK(world.resources().get<Log>().order == std::vector<int>{1});

    commands.remove<Health>(a);
    commands.apply(world);
    CHECK_FALSE(world.registry().all_of<Health>(a));
}

TEST_CASE("Commands queued by commands run in the same apply, after the rest") {
    World world;
    world.resources().emplace<Log>();
    Commands& commands = world.commands();
    commands.push([](World& w) {
        w.resources().get<Log>().order.push_back(1);
        w.commands().push([](World& inner) { inner.resources().get<Log>().order.push_back(3); });
    });
    commands.push([](World& w) { w.resources().get<Log>().order.push_back(2); });
    commands.apply(world);
    CHECK(world.resources().get<Log>().order == std::vector<int>{1, 2, 3});
    CHECK(commands.empty());
}

TEST_CASE("Queued re-parenting keeps the hierarchy whole") {
    World world;
    const Entity parent = world.create();
    const Entity child = world.create();
    world.commands().set_parent(child, parent);
    world.commands().set_parent(parent, child); // a cycle: refused and logged, no change
    world.commands().apply(world);
    CHECK(parent_of(world.registry(), child) == parent);
    CHECK(parent_of(world.registry(), parent) == null_entity);

    world.commands().destroy(parent); // takes the child with it
    world.commands().apply(world);
    CHECK(world.size() == 0);
}

TEST_CASE("The schedule applies a system's commands before the next system runs") {
    World world;
    world.resources().emplace<TagCount>();
    for (const int value : {5, 0, 7, -1}) {
        world.registry().emplace<Health>(world.create(), Health{.value = value});
    }
    Schedule schedule;
    REQUIRE(schedule.add(Phase::Sim, "Tag and cull", tag_and_cull));
    REQUIRE(schedule.add(Phase::Sim, "Count tags", count_tags));
    schedule.run(Phase::Sim, world, {});

    CHECK(world.resources().get<TagCount>().seen == 2);
    CHECK(world.size() == 2);
    CHECK(world.commands().empty());
}
