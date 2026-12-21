#include "jolt_jobs.hpp"

#include <plato/core/assert.hpp>
#include <plato/core/jobs.hpp>

#include <thread>

namespace plato::physics {

JoltJobs::JoltJobs(::plato::JobSystem& jobs, JPH::uint max_jobs, JPH::uint max_barriers)
    : JPH::JobSystemWithBarrier(max_barriers)
    , jobs_(&jobs) {
    available_.Init(max_jobs, max_jobs);
}

JoltJobs::~JoltJobs() {
    // A step waits for its barriers, but a submitted job may still be returning after
    // the waiting thread ran it: wait for those, and only those.
    while (running_.load(std::memory_order_acquire) != 0) {
        std::this_thread::yield();
    }
}

int JoltJobs::GetMaxConcurrency() const {
    return static_cast<int>(jobs_->thread_count());
}

JPH::JobSystem::JobHandle JoltJobs::CreateJob(const char* name, JPH::ColorArg color,
                                              const JobFunction& function,
                                              JPH::uint32 dependencies) {
    JPH::uint32 index = available_.ConstructObject(name, color, this, function, dependencies);
    while (index == AvailableJobs::cInvalidObjectIndex) {
        // All in use: wait for one to finish (Jolt's own pool does the same).
        std::this_thread::yield();
        index = available_.ConstructObject(name, color, this, function, dependencies);
    }
    Job* job = &available_.Get(index);
    JobHandle handle(job); // a reference, so it lives through QueueJob
    if (dependencies == 0) {
        QueueJob(job);
    }
    return handle;
}

void JoltJobs::CreateJobs(const char* name, JPH::ColorArg color, const JobFunction& function,
                          JobHandle* jobs, JPH::uint32 count, JPH::uint32 dependencies) {
    for (JPH::uint32 i = 0; i < count; ++i) {
        jobs[i] = CreateJob(name, color, function, dependencies);
    }
}

void JoltJobs::QueueJob(Job* job) {
    job->AddRef(); // released once it has run
    running_.fetch_add(1, std::memory_order_relaxed);
    jobs_->submit(
        [this, job] {
            job->Execute(); // nothing if the waiting thread ran it first
            job->Release();
            running_.fetch_sub(1, std::memory_order_release);
        },
        JobPriority::High);
}

void JoltJobs::QueueJobs(Job** jobs, JPH::uint count) {
    for (JPH::uint i = 0; i < count; ++i) {
        QueueJob(jobs[i]);
    }
}

void JoltJobs::FreeJob(Job* job) {
    available_.DestructObject(job);
}

} // namespace plato::physics
