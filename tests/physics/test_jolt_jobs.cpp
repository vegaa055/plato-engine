// Jolt's jobs on plato's job system.
#include <plato/core/jobs.hpp>

#include <Jolt/Jolt.h>
#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <thread>

#include "jolt_jobs.hpp" // engine/physics/src: internal to plato::physics

using namespace plato;

TEST_CASE("a job that finds the queue full does not run inside of the one that queues it") {
    JPH::RegisterDefaultAllocator();
    JobSystem jobs({.worker_threads = 1});
    physics::JoltJobs jolt(jobs, 64, 1);
    // The only worker is busy for a while, and the queue is filled meanwhile.
    std::atomic<bool> busy = false;
    jobs.submit(
        [&] {
            busy = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        },
        JobPriority::High);
    while (!busy) {
        std::this_thread::yield();
    }
    std::atomic<u32> others = 0;
    for (u32 i = 0; i < 256; ++i) {
        jobs.submit([&] { ++others; }, JobPriority::High);
    }
    thread_local bool queuing = false;
    std::atomic<u32> inside = 0;
    std::atomic<u32> ran = 0;
    for (u32 i = 0; i < 8; ++i) {
        queuing = true;
        const JPH::JobSystem::JobHandle job = jolt.CreateJob("Test", JPH::Color::sWhite, [&] {
            inside += queuing ? 1U : 0U;
            ++ran;
        });
        queuing = false;
    }
    jobs.wait_all();
    CHECK(others == 256);
    CHECK(ran == 8);
    CHECK(inside == 0);
}
