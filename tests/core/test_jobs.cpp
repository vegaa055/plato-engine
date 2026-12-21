// The job system: parallel_for covers every item once, on valid threads; background jobs
// run whether or not their handles are kept, also when submitted from many threads at
// once; waiting inside a job does not deadlock.
#include <plato/core/jobs.hpp>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <numeric>
#include <thread>
#include <vector>

using namespace plato;

TEST_CASE("parallel_for visits every index exactly once") {
    JobSystem jobs({.worker_threads = 3});
    CHECK(jobs.thread_count() == 4);
    CHECK(jobs.current_thread() == 0);

    constexpr u32 count = 100'000;
    std::vector<std::atomic<u32>> visits(count);
    std::atomic<bool> bad_thread = false;
    std::atomic<bool> bad_range = false;
    jobs.parallel_for(count, 256, [&](u32 begin, u32 end, u32 thread) {
        if (thread >= jobs.thread_count()) {
            bad_thread = true;
        }
        if (begin >= end || end > count) {
            bad_range = true;
        }
        for (u32 i = begin; i < end; ++i) {
            visits[i].fetch_add(1, std::memory_order_relaxed);
        }
    });
    CHECK_FALSE(bad_thread.load());
    CHECK_FALSE(bad_range.load());
    usize wrong = 0;
    for (const auto& visit : visits) {
        wrong += visit.load() != 1 ? 1U : 0U;
    }
    CHECK(wrong == 0);

    usize calls = 0;
    jobs.parallel_for(0, 1, [&](u32, u32, u32) { ++calls; });
    jobs.parallel_for(5, 64, [&](u32 begin, u32 end, u32) { calls += end - begin; });
    CHECK(calls == 5); // nothing for 0 items; 5 items in one part, on this thread
}

TEST_CASE("A parallel loop gives the same results as a plain one") {
    JobSystem jobs({.worker_threads = 4});
    std::vector<f64> in(50'000);
    std::iota(in.begin(), in.end(), 1.0);
    std::vector<f64> parallel(in.size());
    std::vector<f64> plain(in.size());
    const auto work = [](f64 x) { return std::sqrt(x) * std::sin(x) + 1.0 / x; };
    jobs.parallel_for(static_cast<u32>(in.size()), 100, [&](u32 begin, u32 end, u32) {
        for (u32 i = begin; i < end; ++i) {
            parallel[i] = work(in[i]);
        }
    });
    for (usize i = 0; i < in.size(); ++i) {
        plain[i] = work(in[i]);
    }
    CHECK(parallel == plain);
}

TEST_CASE("Submitted jobs run, kept or not, and can be waited on") {
    JobSystem jobs({.worker_threads = 2});
    std::atomic<int> ran = 0;

    JobHandle kept = jobs.submit([&] { ran.fetch_add(1); });
    for (int i = 0; i < 500; ++i) {
        static_cast<void>(jobs.submit([&] { ran.fetch_add(1); }, JobPriority::High));
    }
    jobs.wait(kept);
    CHECK(kept.done());
    jobs.wait_all();
    CHECK(ran.load() == 501);

    CHECK(JobHandle{}.done());
    jobs.wait(JobHandle{}); // nothing to wait for
}

TEST_CASE("Background jobs make progress while this thread does something else") {
    JobSystem jobs({.worker_threads = 1});
    std::atomic<bool> finished = false;
    const JobHandle handle = jobs.submit([&] { finished = true; });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!handle.done() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1)); // not helping: a worker runs it
    }
    CHECK(handle.done());
    CHECK(finished.load());
}

TEST_CASE("Jobs may wait on parallel work of their own") {
    JobSystem jobs({.worker_threads = 2});
    std::atomic<u64> total = 0;
    std::vector<JobHandle> outer;
    for (int j = 0; j < 8; ++j) {
        outer.push_back(jobs.submit(
            [&] {
                jobs.parallel_for(1000, 10, [&](u32 begin, u32 end, u32) {
                    u64 sum = 0;
                    for (u32 i = begin; i < end; ++i) {
                        sum += i;
                    }
                    total.fetch_add(sum);
                });
            },
            JobPriority::High));
    }
    for (const JobHandle& handle : outer) {
        jobs.wait(handle);
    }
    CHECK(total.load() == 8ULL * (999ULL * 1000ULL / 2ULL));
}

TEST_CASE("Destroying the job system waits for its jobs") {
    std::atomic<int> ran = 0;
    {
        JobSystem jobs({.worker_threads = 2});
        for (int i = 0; i < 64; ++i) {
            static_cast<void>(jobs.submit([&] {
                std::this_thread::sleep_for(std::chrono::microseconds(200));
                ran.fetch_add(1);
            }));
        }
    }
    CHECK(ran.load() == 64);
}

TEST_CASE("Jobs submitted from many threads at once, their handles dropped, all run") {
    // Each job submits two more until a tree of 2^14 - 1 has run: workers submitting
    // together, and nobody keeping a handle (as Jolt's job adapter does).
    JobSystem jobs({.worker_threads = 4});
    std::atomic<int> ran = 0;
    struct Tree {
        JobSystem* jobs;
        std::atomic<int>* ran;
        void grow(int depth) const {
            ran->fetch_add(1);
            if (depth > 1) {
                for (int i = 0; i < 2; ++i) {
                    static_cast<void>(jobs->submit([tree = *this, depth] { tree.grow(depth - 1); },
                                                   JobPriority::High));
                }
            }
        }
    };
    const Tree tree{&jobs, &ran};
    for (int round = 0; round < 8; ++round) {
        tree.grow(14);
        jobs.wait_all();
    }
    CHECK(ran.load() == 8 * ((1 << 14) - 1));
}
