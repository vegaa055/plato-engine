// The job system: work spread over a pool of threads (enkiTS, hidden behind this API).
//
//   JobSystem jobs({});                      // one worker per hardware thread, less one
//
//   // Split a loop over the workers and this thread; returns when every part is done.
//   jobs.parallel_for(count, 64, [&](u32 begin, u32 end, u32 thread) {
//       for (u32 i = begin; i < end; ++i) { out[i] = work(in[i]); }
//   });
//
//   // Run something in the background; check on it or wait for it later.
//   JobHandle load = jobs.submit([path] { parse(path); }, JobPriority::Low);
//   ...
//   jobs.wait(load);                         // this thread helps until it is done
//
// Rules:
//   - The API may be used from the thread that created the JobSystem (the main thread)
//     and from inside jobs. Other threads may not use it (enkiTS's rule).
//   - A waiting thread runs other jobs meanwhile, so waiting inside a job is fine and
//     cannot deadlock the pool. parallel_for runs only high-priority ones meanwhile, so a
//     background load never holds up a frame's parallel work on the waiting thread.
//   - `thread` in parallel_for is in [0, thread_count()): an index for per-thread
//     scratch space. 0 is the main thread.
//   - Parts of a parallel_for run in any order, at once: each must write only its own
//     outputs. Results are then the same as a plain loop's, run after run.
//   - Destroying the JobSystem waits for every job still queued or running.
#pragma once

#include <plato/core/types.hpp>

#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace plato {

namespace detail {
struct SubmittedJob;
}

struct JobSystemDesc {
    /// Threads in the pool besides the creating thread. 0: one fewer than the hardware
    /// threads. At least 1, so background jobs make progress while the main thread works.
    u32 worker_threads = 0;
};

/// High: frame work, waited on soon. Low: background work (loading), which runs when no
/// high-priority job is waiting.
enum class JobPriority : u8 { High, Low };

/// A submitted job: whether it has finished. Copies share the job. An empty handle is
/// done.
class JobHandle {
public:
    JobHandle() = default;
    [[nodiscard]] bool done() const noexcept;
    [[nodiscard]] bool valid() const noexcept { return job_ != nullptr; }

private:
    friend class JobSystem;
    explicit JobHandle(std::shared_ptr<detail::SubmittedJob> job)
        : job_(std::move(job)) {}

    std::shared_ptr<detail::SubmittedJob> job_;
};

class JobSystem {
public:
    using Job = std::move_only_function<void()>;
    /// One part of a parallel_for: [begin, end) on thread `thread`.
    using RangeFn = void (*)(void* context, u32 begin, u32 end, u32 thread);

    explicit JobSystem(const JobSystemDesc& desc);
    ~JobSystem();
    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;
    JobSystem(JobSystem&&) noexcept;
    JobSystem& operator=(JobSystem&&) noexcept;

    /// Threads that run jobs: the workers and the creating thread.
    [[nodiscard]] u32 thread_count() const noexcept;
    /// This thread's index in [0, thread_count()); 0 is the creating thread.
    [[nodiscard]] u32 current_thread() const noexcept;

    /// Calls fn(begin, end, thread) over [0, count) in parts of at least `min_range`
    /// items, on the workers and this thread. Returns when all parts are done.
    template <class F>
        requires std::is_invocable_v<F&, u32, u32, u32>
    void parallel_for(u32 count, u32 min_range, F&& fn) {
        run_parallel(
            count, min_range,
            [](void* context, u32 begin, u32 end, u32 thread) {
                (*static_cast<std::remove_reference_t<F>*>(context))(begin, end, thread);
            },
            std::addressof(fn));
    }

    /// Queues a job and returns at once. The job system keeps it alive until it has
    /// run, whether or not the handle is kept.
    JobHandle submit(Job job, JobPriority priority = JobPriority::Low);
    /// Runs jobs on this thread until `handle`'s has finished.
    void wait(const JobHandle& handle);
    /// Runs jobs on this thread until none are queued or running.
    void wait_all();

private:
    void run_parallel(u32 count, u32 min_range, RangeFn fn, void* context);

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace plato
