// Swapchain: the window's chain of presentable images.
//
// Images are sRGB (B8G8R8A8_SRGB where available), so shaders and clear colours work
// in linear colour and the hardware encodes on write. Images can be cleared, rendered
// to and copied into (transfer destination).
//
// Acquire and present report OutOfDate/Suboptimal instead of failing: the window was
// resized or moved to another display, and the owner should recreate() the swapchain.
// Only real failures (device lost, surface lost) come back as errors.
//
// recreate() does not stall the GPU. The old swapchain is handed to the new one
// (oldSwapchain, so the switch is seamless) and its destruction goes to a
// DeletionQueue, to run once frames still using it have finished.
//
// A window with no area (minimized) cannot have a swapchain: Vulkan forbids a zero
// extent. create() and recreate() then leave the swapchain empty (ready() is false, no
// images) instead of failing. format() is still known, chosen from the surface when the
// Swapchain is created, so pipelines can be built before the first image exists. The
// owner calls recreate() again once the window has a size.
#pragma once

#include <plato/core/types.hpp>
#include <plato/rhi/vulkan.hpp>

#include <span>
#include <string_view>
#include <vector>

namespace plato::rhi {

class Device;
class DeletionQueue;

struct SwapchainDesc {
    u32 width = 0; ///< Window size in pixels.
    u32 height = 0;
    /// FIFO (vsync, always available) when true. When false, MAILBOX (no tearing, low
    /// latency) if supported, else IMMEDIATE (may tear), else FIFO.
    bool vsync = true;
};

enum class SwapchainStatus : u8 {
    Ok,
    Suboptimal, ///< Still works, but should be recreated soon (it no longer matches).
    OutOfDate,  ///< Unusable until recreated. Nothing was acquired or presented.
};

struct AcquiredImage {
    SwapchainStatus status = SwapchainStatus::Ok;
    u32 index = 0; ///< Valid unless status is OutOfDate.
};

class Swapchain {
public:
    [[nodiscard]] static Result<Swapchain> create(const Device& device, const SwapchainDesc& desc);

    ~Swapchain();
    Swapchain(Swapchain&& other) noexcept;
    Swapchain& operator=(Swapchain&& other) noexcept;
    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;

    /// Replace the swapchain, e.g. after a resize. The old one is destroyed through
    /// `deletions` once the GPU timeline reaches `safe_after`. On failure, or when the
    /// surface has no area, the swapchain is left empty (the old one is retired either
    /// way, as Vulkan requires).
    [[nodiscard]] Result<void> recreate(const SwapchainDesc& desc, DeletionQueue& deletions,
                                        u64 safe_after);

    /// Get the next image to render into (only when ready()). `signal` is signalled when it is
    /// ready.
    [[nodiscard]] Result<AcquiredImage> acquire(VkSemaphore signal);
    /// Queue image `index` for display once `wait` is signalled.
    [[nodiscard]] Result<SwapchainStatus> present(VkQueue queue, VkSemaphore wait, u32 index);

    /// There are images to acquire. False while the surface has no area (minimized).
    [[nodiscard]] bool ready() const noexcept { return swapchain_ != VK_NULL_HANDLE; }
    [[nodiscard]] VkSwapchainKHR handle() const noexcept { return swapchain_; }
    /// Known from create() on, even while the swapchain is empty.
    [[nodiscard]] VkFormat format() const noexcept { return surface_format_.format; }
    [[nodiscard]] VkExtent2D extent() const noexcept { return extent_; }
    [[nodiscard]] VkPresentModeKHR present_mode() const noexcept { return present_mode_; }
    [[nodiscard]] u32 image_count() const noexcept { return static_cast<u32>(images_.size()); }
    [[nodiscard]] std::span<const VkImage> images() const noexcept { return images_; }
    [[nodiscard]] std::span<const VkImageView> image_views() const noexcept { return views_; }
    /// Whether its images can be copied from (TRANSFER_SRC), for screenshots.
    [[nodiscard]] bool copyable() const noexcept { return copyable_; }

private:
    explicit Swapchain(const Device& device) noexcept
        : device_(&device) {}
    [[nodiscard]] Result<void> build(const SwapchainDesc& desc, VkSwapchainKHR old_swapchain);
    void destroy() noexcept;

    const Device* device_ = nullptr;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkSurfaceFormatKHR surface_format_{};
    VkExtent2D extent_{};
    VkPresentModeKHR present_mode_ = VK_PRESENT_MODE_FIFO_KHR;
    bool copyable_ = false;
    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;
};

[[nodiscard]] std::string_view to_string(VkPresentModeKHR mode) noexcept;

} // namespace plato::rhi
