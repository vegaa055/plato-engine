// Timeline: a Vulkan timeline semaphore used as the GPU's progress counter.
//
// Every queue submission signals the next value (1, 2, 3, ...). completed() is the
// highest value the GPU has finished, so "has the GPU finished frame N?" and "is it
// safe to delete this?" are both one comparison. It replaces per-frame fences.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/vulkan.hpp>

#include <string_view>

namespace plato::rhi {

class Device;

class Timeline {
public:
    [[nodiscard]] static Result<Timeline> create(const Device& device, std::string_view name);

    ~Timeline();
    Timeline(Timeline&& other) noexcept;
    Timeline& operator=(Timeline&& other) noexcept;
    Timeline(const Timeline&) = delete;
    Timeline& operator=(const Timeline&) = delete;

    /// Reserve the value the next submission signals. Values only go up.
    [[nodiscard]] u64 next_value() noexcept { return ++last_submitted_; }
    /// The most recently reserved value (0 before the first submission).
    [[nodiscard]] u64 last_submitted() const noexcept { return last_submitted_; }

    /// The highest value the GPU has signalled.
    [[nodiscard]] Result<u64> completed() const;
    /// Block until the GPU reaches `value`. Returns at once for values already reached.
    [[nodiscard]] Result<void> wait(u64 value) const;

    /// For VkSemaphoreSubmitInfo: signal `value` on this semaphore.
    [[nodiscard]] VkSemaphoreSubmitInfo signal_info(u64 value,
                                                    VkPipelineStageFlags2 stage) const noexcept;
    [[nodiscard]] VkSemaphore handle() const noexcept { return semaphore_; }

private:
    Timeline(const Device& device, VkSemaphore semaphore) noexcept
        : device_(&device)
        , semaphore_(semaphore) {}

    const Device* device_ = nullptr;
    VkSemaphore semaphore_ = VK_NULL_HANDLE;
    u64 last_submitted_ = 0;
};

} // namespace plato::rhi
