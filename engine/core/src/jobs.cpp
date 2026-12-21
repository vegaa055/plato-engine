#include <plato/core/assert.hpp>
#include <plato/core/jobs.hpp>
#include <plato/core/profile.hpp>

#include <algorithm>
#include <format>
#include <mutex>
#include <string>
#include <vector>

#include <TaskScheduler.h>

namespace plato {

namespace detail {

struct SubmittedJob final : enki::ITaskSet {
    explicit SubmittedJob(JobSystem::Job job_)
        : enki::ITaskSet(1)
        , job(std::move(job_)) {}

    void ExecuteRange(enki::TaskSetPartition, uint32_t) override {
        PLATO_PROFILE_ZONE("Job");
        job();
        job = nullptr; // release what the job captured as soon as it has run
    }

    JobSystem::Job job;
};

} // namespace detail

namespace {

class ParallelFor final : public enki::ITaskSet {
public:
    ParallelFor(u32 count, u32 min_range, JobSystem::RangeFn fn, void* context)
        : enki::ITaskSet(count, std::max(min_range, 1U))
        , fn_(fn)
        , context_(context) {}

    void ExecuteRange(enki::TaskSetPartition range, uint32_t thread) override {
        fn_(context_, range.start, range.end, thread);
    }

private:
    JobSystem::RangeFn fn_;
    void* context_;
};

enki::TaskPriority to_enki(JobPriority priority) {
    return priority == JobPriority::High ? enki::TASK_PRIORITY_HIGH : enki::TASK_PRIORITY_LOW;
}

void name_worker([[maybe_unused]] uint32_t thread) {
    // Tracy copies the name.
    PLATO_PROFILE_THREAD_NAME(std::format("Worker {}", thread).c_str());
}

} // namespace

struct JobSystem::Impl {
    enki::TaskScheduler scheduler;
    /// Submitted jobs not yet known to have finished: kept alive until they have.
    std::mutex mutex;
    std::vector<std::shared_ptr<detail::SubmittedJob>> in_flight;

    void check_thread() const {
        PLATO_ASSERT(scheduler.GetThreadNum() != enki::NO_THREAD_NUM,
                     "the job system is used from a thread it does not know (only the creating "
                     "thread and jobs may use it)");
    }

    /// Drops finished jobs. Under `mutex`.
    void prune() {
        std::erase_if(in_flight, [](const auto& job) { return job->GetIsComplete(); });
    }
};

bool JobHandle::done() const noexcept {
    return job_ == nullptr || job_->GetIsComplete();
}

JobSystem::JobSystem(const JobSystemDesc& desc)
    : impl_(std::make_unique<Impl>()) {
    enki::TaskSchedulerConfig config;
    const u32 hardware = enki::GetNumHardwareThreads();
    config.numTaskThreadsToCreate =
        desc.worker_threads != 0 ? desc.worker_threads : std::max(hardware, 2U) - 1;
    config.profilerCallbacks.threadStart = name_worker;
    impl_->scheduler.Initialize(config);
}

JobSystem::~JobSystem() {
    if (impl_) {
        impl_->scheduler.WaitforAllAndShutdown();
    }
}

JobSystem::JobSystem(JobSystem&&) noexcept = default;
JobSystem& JobSystem::operator=(JobSystem&& other) noexcept {
    if (this != &other) {
        if (impl_) {
            impl_->scheduler.WaitforAllAndShutdown();
        }
        impl_ = std::move(other.impl_);
    }
    return *this;
}

u32 JobSystem::thread_count() const noexcept {
    return impl_->scheduler.GetNumTaskThreads();
}

u32 JobSystem::current_thread() const noexcept {
    return impl_->scheduler.GetThreadNum();
}

void JobSystem::run_parallel(u32 count, u32 min_range, RangeFn fn, void* context) {
    if (count == 0) {
        return;
    }
    impl_->check_thread();
    if (count <= min_range) {
        fn(context, 0, count, current_thread()); // one part: no hand-off
        return;
    }
    ParallelFor task(count, min_range, fn, context);
    task.m_Priority = enki::TASK_PRIORITY_HIGH;
    impl_->scheduler.AddTaskSetToPipe(&task);
    // Only high-priority work meanwhile: a long background load would hold this up.
    impl_->scheduler.WaitforTask(&task, enki::TASK_PRIORITY_HIGH);
}

JobHandle JobSystem::submit(Job job, JobPriority priority) {
    impl_->check_thread();
    auto task = std::make_shared<detail::SubmittedJob>(std::move(job));
    task->m_Priority = to_enki(priority);
    // Queued before it is kept: until then it counts as complete, and another thread's
    // prune() would drop it, freeing it once queued if the caller drops the handle.
    impl_->scheduler.AddTaskSetToPipe(task.get());
    {
        const std::scoped_lock lock(impl_->mutex);
        impl_->prune();
        impl_->in_flight.push_back(task);
    }
    return JobHandle(std::move(task));
}

void JobSystem::wait(const JobHandle& handle) {
    if (handle.job_ != nullptr) {
        impl_->check_thread();
        impl_->scheduler.WaitforTask(handle.job_.get());
    }
}

void JobSystem::wait_all() {
    impl_->check_thread();
    impl_->scheduler.WaitforAll();
    const std::scoped_lock lock(impl_->mutex);
    impl_->prune();
}

} // namespace plato
