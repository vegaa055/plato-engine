// Jolt's jobs on the engine's job system (ADR 0026).
//
// Jolt splits a step into jobs with dependencies and waits for them at barriers. Each
// job that becomes ready is submitted to plato::JobSystem at high priority; the thread
// waiting at the barrier runs ready jobs too (JobSystemWithBarrier), so a step never
// waits on a busy pool. A job runs once, whichever thread gets to it first.
//
// Jolt queues jobs from the thread that steps it and from inside its own jobs: both are
// threads the engine's job system may be used from.
#pragma once

// clang-format off
#include <Jolt/Jolt.h> // first: the other Jolt headers need what it sets up
// clang-format on

#include <Jolt/Core/FixedSizeFreeList.h>
#include <Jolt/Core/JobSystemWithBarrier.h>

#include <atomic>

namespace plato {
class JobSystem;
}

namespace plato::physics {

class JoltJobs final : public JPH::JobSystemWithBarrier {
public:
    JoltJobs(::plato::JobSystem& jobs, JPH::uint max_jobs, JPH::uint max_barriers);
    ~JoltJobs() override;
    JoltJobs(const JoltJobs&) = delete;
    JoltJobs& operator=(const JoltJobs&) = delete;

    [[nodiscard]] ::plato::JobSystem& jobs() const noexcept { return *jobs_; }

    int GetMaxConcurrency() const override;
    JobHandle CreateJob(const char* name, JPH::ColorArg color, const JobFunction& function,
                        JPH::uint32 dependencies = 0) override;
    void CreateJobs(const char* name, JPH::ColorArg color, const JobFunction& function,
                    JobHandle* jobs, JPH::uint32 count, JPH::uint32 dependencies = 0) override;

protected:
    void QueueJob(Job* job) override;
    void QueueJobs(Job** jobs, JPH::uint count) override;
    void FreeJob(Job* job) override;

private:
    using AvailableJobs = JPH::FixedSizeFreeList<Job>;

    ::plato::JobSystem* jobs_;
    AvailableJobs available_;
    std::atomic<JPH::uint32> running_{0}; ///< submitted and not yet finished
};

} // namespace plato::physics
