// Event queues: each reader sees each event once and in order, events live for two
// updates, and the schedule updates Frame and Tick queues at the right moments.
#include <plato/ecs/events.hpp>
#include <plato/ecs/schedule.hpp>

#include <doctest/doctest.h>

#include <vector>

using namespace plato;
using namespace plato::ecs;

namespace {

struct Ping {
    int value = 0;
};
struct Pong {
    int value = 0;
};

std::vector<int> values(const EventRange<Ping>& range) {
    std::vector<int> out;
    for (const Ping& ping : range) {
        out.push_back(ping.value);
    }
    return out;
}

/// What the test systems saw, per run.
struct Seen {
    std::vector<std::vector<int>> runs;
};

void read_pings(World& world, const SystemContext& context) {
    std::vector<int> run;
    for (const Ping& ping : read_events<Ping>(world, context)) {
        run.push_back(ping.value);
    }
    world.resources().get<Seen>().runs.push_back(run);
}

void send_ping(World& world, const SystemContext& context) {
    send_event(world, Ping{.value = static_cast<int>(context.tick)});
}

} // namespace

TEST_CASE("Every reader sees every event once, in order") {
    Events<Ping> queue;
    EventCursor first;
    EventCursor second;
    queue.send({1});
    queue.send({2});
    CHECK(values(queue.read(first)) == std::vector<int>{1, 2});
    CHECK(queue.read(first).empty()); // nothing new
    queue.send({3});
    CHECK(values(queue.read(first)) == std::vector<int>{3});
    CHECK(values(queue.read(second)) == std::vector<int>{1, 2, 3}); // independent
}

TEST_CASE("Events live for two updates") {
    Events<Ping> queue;
    EventCursor slow;
    EventCursor fast;
    queue.send({1});
    CHECK(values(queue.read(fast)) == std::vector<int>{1});
    queue.update();
    queue.send({2});
    CHECK(queue.size() == 2);
    CHECK(values(queue.read(fast)) == std::vector<int>{2});
    queue.update(); // 1 is dropped
    queue.send({3});
    CHECK(values(queue.read(slow)) == std::vector<int>{2, 3}); // it missed 1
    CHECK(values(queue.read(fast)) == std::vector<int>{3});

    queue.clear();
    CHECK(queue.size() == 0);
    CHECK(queue.read(fast).empty());
    queue.send({4});
    CHECK(values(queue.read(fast)) == std::vector<int>{4});
}

TEST_CASE("Frame events reach readers before and after the sender, once each") {
    World world;
    add_events<Ping>(world, EventCadence::Frame);
    CHECK(&add_events<Ping>(world, EventCadence::Frame) == &events<Ping>(world)); // once
    world.resources().emplace<Seen>();
    Schedule schedule;
    REQUIRE(schedule.add(Phase::Input, "Read", read_pings));
    REQUIRE(schedule.add(Phase::Render, "Send", send_ping));

    for (u64 frame = 0; frame < 3; ++frame) {
        schedule.run(Phase::Input, world, {.tick = frame});
        schedule.run(Phase::Render, world, {.tick = frame});
    }
    // Frame 0 reads nothing; each later frame reads the previous frame's ping.
    const auto& runs = world.resources().get<Seen>().runs;
    REQUIRE(runs.size() == 3);
    CHECK(runs[0].empty());
    CHECK(runs[1] == std::vector<int>{0});
    CHECK(runs[2] == std::vector<int>{1});
}

TEST_CASE("Tick events wait through frames that run no tick") {
    World world;
    add_events<Ping>(world, EventCadence::Tick);
    world.resources().emplace<Seen>();
    Schedule schedule;
    REQUIRE(schedule.add(Phase::Input, "Send", send_ping));
    REQUIRE(schedule.add(Phase::Sim, "Read", read_pings));

    // Three frames with no tick (fast rendering, or paused): nothing is dropped.
    for (u64 frame = 0; frame < 3; ++frame) {
        schedule.run(Phase::Input, world, {.tick = frame});
    }
    // Two ticks in one frame: the first reads all three, the second nothing new.
    for (int tick = 0; tick < 2; ++tick) {
        schedule.run(Phase::Sim, world, {});
        schedule.run(Phase::PostSim, world, {});
    }
    const auto& runs = world.resources().get<Seen>().runs;
    REQUIRE(runs.size() == 2);
    CHECK(runs[0] == std::vector<int>{0, 1, 2});
    CHECK(runs[1].empty());
    CHECK(events<Ping>(world).size() == 0); // two ticks later: gone

    clear_events(world);
}
