#include <plato/core/log.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/swapchain.hpp>

#include <format>
#include <string>
#include <utility>

#include <VkBootstrap.h>

namespace plato::rhi {

std::string_view to_string(VkPresentModeKHR mode) noexcept {
    switch (mode) {
    case VK_PRESENT_MODE_IMMEDIATE_KHR: return "immediate";
    case VK_PRESENT_MODE_MAILBOX_KHR: return "mailbox";
    case VK_PRESENT_MODE_FIFO_KHR: return "FIFO (vsync)";
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "FIFO relaxed";
    default: return "other";
    }
}

std::string_view to_string(VkFormat format) noexcept {
    switch (format) {
    case VK_FORMAT_B8G8R8A8_SRGB: return "B8G8R8A8_SRGB";
    case VK_FORMAT_R8G8B8A8_SRGB: return "R8G8B8A8_SRGB";
    case VK_FORMAT_B8G8R8A8_UNORM: return "B8G8R8A8_UNORM";
    case VK_FORMAT_R8G8B8A8_UNORM: return "R8G8B8A8_UNORM";
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return "A2B10G10R10_UNORM";
    default: return "other";
    }
}

Result<Swapchain> Swapchain::create(const Device& device, const SwapchainDesc& desc) {
    if (device.surface() == VK_NULL_HANDLE) {
        return fail(ErrorCode::InvalidArgument, "a headless device has no surface to present to");
    }
    Swapchain swapchain(device);
    if (auto built = swapchain.build(desc, VK_NULL_HANDLE); !built) {
        return std::unexpected(built.error());
    }
    return swapchain;
}

Swapchain::~Swapchain() {
    destroy();
}

Swapchain::Swapchain(Swapchain&& other) noexcept
    : device_(other.device_)
    , swapchain_(std::exchange(other.swapchain_, VK_NULL_HANDLE))
    , format_(other.format_)
    , extent_(other.extent_)
    , present_mode_(other.present_mode_)
    , images_(std::move(other.images_))
    , views_(std::move(other.views_)) {}

Swapchain& Swapchain::operator=(Swapchain&& other) noexcept {
    if (this != &other) {
        destroy();
        device_ = other.device_;
        swapchain_ = std::exchange(other.swapchain_, VK_NULL_HANDLE);
        format_ = other.format_;
        extent_ = other.extent_;
        present_mode_ = other.present_mode_;
        images_ = std::move(other.images_);
        views_ = std::move(other.views_);
    }
    return *this;
}

Result<void> Swapchain::recreate(const SwapchainDesc& desc, DeletionQueue& deletions,
                                 u64 safe_after) {
    const VkSwapchainKHR old = std::exchange(swapchain_, VK_NULL_HANDLE);
    std::vector<VkImageView> old_views = std::move(views_);
    views_.clear();
    images_.clear();

    auto built = build(desc, old);

    // Frames already submitted may still render to (and present) the old images.
    const VkDevice device = device_->device();
    deletions.push(safe_after, [device, old, views = std::move(old_views)] {
        for (const VkImageView view : views) {
            vkDestroyImageView(device, view, nullptr);
        }
        if (old != VK_NULL_HANDLE) {
            vkDestroySwapchainKHR(device, old, nullptr);
        }
    });
    return built;
}

Result<void> Swapchain::build(const SwapchainDesc& desc, VkSwapchainKHR old_swapchain) {
    vkb::SwapchainBuilder builder(device_->physical_device(), device_->device(), device_->surface(),
                                  device_->graphics_queue().family,
                                  device_->present_queue().family);
    builder.set_desired_format({VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
        .add_fallback_format({VK_FORMAT_R8G8B8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
        .set_desired_extent(desc.width, desc.height)
        .set_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                               VK_IMAGE_USAGE_TRANSFER_DST_BIT)
        .set_old_swapchain(old_swapchain);
    if (desc.vsync) {
        builder.set_desired_present_mode(VK_PRESENT_MODE_FIFO_KHR);
    } else {
        builder.set_desired_present_mode(VK_PRESENT_MODE_MAILBOX_KHR)
            .add_fallback_present_mode(VK_PRESENT_MODE_IMMEDIATE_KHR)
            .add_fallback_present_mode(VK_PRESENT_MODE_FIFO_KHR);
    }

    auto built = builder.build();
    if (!built) {
        return fail(
            ErrorCode::GraphicsApi, "Could not create the swapchain: {}{}", built.error().message(),
            built.vk_result() != VK_SUCCESS ? std::format(" ({})", to_string(built.vk_result()))
                                            : std::string());
    }
    vkb::Swapchain& created = *built;
    auto images_and_views = created.get_images_and_image_views();
    if (!images_and_views) {
        vkb::destroy_swapchain(created);
        return fail(ErrorCode::GraphicsApi, "Could not get the swapchain images: {}",
                    images_and_views.error().message());
    }

    swapchain_ = created.swapchain;
    format_ = created.image_format;
    extent_ = created.extent;
    present_mode_ = created.present_mode;
    images_ = std::move(images_and_views->first);
    views_ = std::move(images_and_views->second);

    device_->set_debug_name(swapchain_, "Swapchain");
    for (usize i = 0; i < images_.size(); ++i) {
        device_->set_debug_name(images_[i], std::format("Swapchain image {}", i));
        device_->set_debug_name(views_[i], std::format("Swapchain view {}", i));
    }
    PLATO_LOG_INFO("Swapchain {}x{}, {} images, {}, {}", extent_.width, extent_.height,
                   images_.size(), to_string(format_), to_string(present_mode_));
    return {};
}

void Swapchain::destroy() noexcept {
    if (device_ == nullptr || swapchain_ == VK_NULL_HANDLE) {
        return;
    }
    for (const VkImageView view : views_) {
        vkDestroyImageView(device_->device(), view, nullptr);
    }
    views_.clear();
    images_.clear();
    vkDestroySwapchainKHR(device_->device(), swapchain_, nullptr);
    swapchain_ = VK_NULL_HANDLE;
}

Result<AcquiredImage> Swapchain::acquire(VkSemaphore signal) {
    AcquiredImage acquired;
    const VkResult result = vkAcquireNextImageKHR(device_->device(), swapchain_, UINT64_MAX, signal,
                                                  VK_NULL_HANDLE, &acquired.index);
    switch (result) {
    case VK_SUCCESS: return acquired;
    case VK_SUBOPTIMAL_KHR: acquired.status = SwapchainStatus::Suboptimal; return acquired;
    case VK_ERROR_OUT_OF_DATE_KHR: acquired.status = SwapchainStatus::OutOfDate; return acquired;
    default: return vk_fail("vkAcquireNextImageKHR", result);
    }
}

Result<SwapchainStatus> Swapchain::present(VkQueue queue, VkSemaphore wait, u32 index) {
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &wait;
    info.swapchainCount = 1;
    info.pSwapchains = &swapchain_;
    info.pImageIndices = &index;
    const VkResult result = vkQueuePresentKHR(queue, &info);
    switch (result) {
    case VK_SUCCESS: return SwapchainStatus::Ok;
    case VK_SUBOPTIMAL_KHR: return SwapchainStatus::Suboptimal;
    case VK_ERROR_OUT_OF_DATE_KHR: return SwapchainStatus::OutOfDate;
    default: return vk_fail("vkQueuePresentKHR", result);
    }
}

} // namespace plato::rhi
