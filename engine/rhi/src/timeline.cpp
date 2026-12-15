#include <plato/rhi/device.hpp>
#include <plato/rhi/timeline.hpp>

#include <utility>

namespace plato::rhi {

Result<Timeline> Timeline::create(const Device& device, std::string_view name) {
    VkSemaphoreTypeCreateInfo type{};
    type.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type.initialValue = 0;

    VkSemaphoreCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    info.pNext = &type;

    VkSemaphore semaphore = VK_NULL_HANDLE;
    if (const VkResult r = vkCreateSemaphore(device.device(), &info, nullptr, &semaphore);
        r != VK_SUCCESS) {
        return vk_fail("vkCreateSemaphore (timeline)", r);
    }
    device.set_debug_name(semaphore, name);
    return Timeline(device, semaphore);
}

Timeline::~Timeline() {
    if (semaphore_ != VK_NULL_HANDLE) {
        vkDestroySemaphore(device_->device(), semaphore_, nullptr);
    }
}

Timeline::Timeline(Timeline&& other) noexcept
    : device_(other.device_)
    , semaphore_(std::exchange(other.semaphore_, VK_NULL_HANDLE))
    , last_submitted_(other.last_submitted_) {}

Timeline& Timeline::operator=(Timeline&& other) noexcept {
    if (this != &other) {
        if (semaphore_ != VK_NULL_HANDLE) {
            vkDestroySemaphore(device_->device(), semaphore_, nullptr);
        }
        device_ = other.device_;
        semaphore_ = std::exchange(other.semaphore_, VK_NULL_HANDLE);
        last_submitted_ = other.last_submitted_;
    }
    return *this;
}

Result<u64> Timeline::completed() const {
    u64 value = 0;
    if (const VkResult r = vkGetSemaphoreCounterValue(device_->device(), semaphore_, &value);
        r != VK_SUCCESS) {
        return vk_fail("vkGetSemaphoreCounterValue", r);
    }
    return value;
}

Result<void> Timeline::wait(u64 value) const {
    if (value == 0) {
        return {};
    }
    VkSemaphoreWaitInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    info.semaphoreCount = 1;
    info.pSemaphores = &semaphore_;
    info.pValues = &value;
    if (const VkResult r = vkWaitSemaphores(device_->device(), &info, UINT64_MAX);
        r != VK_SUCCESS) {
        return vk_fail("vkWaitSemaphores", r);
    }
    return {};
}

VkSemaphoreSubmitInfo Timeline::signal_info(u64 value, VkPipelineStageFlags2 stage) const noexcept {
    VkSemaphoreSubmitInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    info.semaphore = semaphore_;
    info.value = value;
    info.stageMask = stage;
    return info;
}

} // namespace plato::rhi
