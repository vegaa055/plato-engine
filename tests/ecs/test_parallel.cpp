// Parallel stages: how declared access groups systems, that every system still runs,
// and that commands from one stage are applied in system order however threads finish.
#include <plato/core/jobs.hpp>
#include <plato/ecs/schedule.hpp>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

using namespace plato;
using namespace plato::ecs;

namespace {

struct A {
    int value = 0;
};
struct B {
    int value = 0;
};
struct Order {
    std::vector<int> applied;
};

std::atomic<int> runs_seen{0};

void count_run(World&, const SystemContext&) {
    runs_seen.fetch_add(1);
}

template <int N>
void queue_after_delay(World&, const SystemContext& context) {
    // The first system sleeps longest, so it usually finishes last.
    std::this_thread::sleep_for(std::chrono::microseconds((4 - N) * 300));
    context.commands().push(
        [](World& world) { world.resources().get<Order>().applied.push_back(N); });
}

void touch_a(World& world, const SystemContext&) {
    for (auto [entity, a] : world.registry().view<A>().each()) {
        ++a.value;
    }
}
void touch_b(World& world, const SystemContext&) {
    for (auto [entity, b] : world.registry().view<B>().each()) {
        b.value += 10;
    }
}

} // namespace

TEST_CASE("Systems that do not conflict share a stage") {
    Schedule schedule;
    REQUIRE(schedule.add(Phase::Sim, "write A", count_run, Access().write<A>()));
    REQUIRE(schedule.add(Phase::Sim, "write B", count_run, Access().write<B>()));
    REQUIRE(schedule.add(Phase::Sim, "read A", count_run, Access().read<A>())); // after write A
    REQUIRE(schedule.add(Phase::Sim, "read A again", count_run, Access().read<A>())); // with read A
    REQUIRE(schedule.add(Phase::Sim, "nothing", count_run, Access::none()));          // with them
    REQUIRE(schedule.add(Phase::Sim, "undeclared", count_run));                       // alone
    REQUIRE(schedule.add(Phase::Sim, "write B again", count_run, Access().write<B>()));
    REQUIRE(schedule.add(Phase::Sim, "event reader", count_run, Access().read_events<A>()));

    CHECK(schedule.stage_count(Phase::Sim) == 4);
    const auto stage = [&](std::string_view name) { return schedule.find(name)->stage; };
    CHECK(stage("write A") == 0);
    CHECK(stage("write B") == 0);
    CHECK(stage("read A") == 1);
    CHECK(stage("read A again") == 1);
    CHECK(stage("nothing") == 1);
    CHECK(stage("undeclared") == 2);
    CHECK(stage("write B again") == 3);
    CHECK(stage("event reader") == 3);

    // Disabling a system re-plans the phase.
    REQUIRE(schedule.set_enabled("undeclared", false));
    CHECK(schedule.stage_count(Phase::Sim) == 2);
    CHECK(schedule.stage_count(Phase::Render) == 0);

    JobSystem jobs({.worker_threads = 3});
    schedule.set_jobs(&jobs);
    World world;
    runs_seen = 0;
    schedule.run(Phase::Sim, world, {});
    CHECK(runs_seen.load() == 7); // every enabled system ran once
}

TEST_CASE("A parallel stage's commands are applied in system order") {
    JobSystem jobs({.worker_threads = 3});
    Schedule schedule;
    schedule.set_jobs(&jobs);
    REQUIRE(schedule.add(Phase::Sim, "1", queue_after_delay<1>, Access::none()));
    REQUIRE(schedule.add(Phase::Sim, "2", queue_after_delay<2>, Access::none()));
    REQUIRE(schedule.add(Phase::Sim, "3", queue_after_delay<3>, Access::none()));
    CHECK(schedule.stage_count(Phase::Sim) == 1);

    World world;
    world.resources().emplace<Order>();
    for (int run = 0; run < 20; ++run) {
        world.resources().get<Order>().applied.clear();
        schedule.run(Phase::Sim, world, {});
        CHECK(world.resources().get<Order>().applied == std::vector<int>{1, 2, 3});
    }
}

TEST_CASE("Parallel systems see a consistent world and write their own components") {
    JobSystem jobs({.worker_threads = 3});
    Schedule schedule;
    schedule.set_jobs(&jobs);
    REQUIRE(schedule.add(Phase::Sim, "A", touch_a, Access().write<A>()));
    REQUIRE(schedule.add(Phase::Sim, "B", touch_b, Access().write<B>()));

    World world;
    for (int i = 0; i < 1000; ++i) {
        const Entity entity = world.create();
        world.registry().emplace<A>(entity);
        if (i % 2 == 0) {
            world.registry().emplace<B>(entity);
        }
    }
    for (int run = 0; run < 50; ++run) {
        schedule.run(Phase::Sim, world, {});
    }
    for (auto [entity, a] : world.registry().view<A>().each()) {
        CHECK(a.value == 50);
    }
    for (auto [entity, b] : world.registry().view<B>().each()) {
        CHECK(b.value == 500);
    }
}
