#include <plato/core/log.hpp>
#include <plato/platform/window.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/swapchain.hpp>

#include <format>
#include <optional>
#include <utility>
#include <vector>

namespace plato::render {
namespace {

/// Layout transition for a whole colour image (synchronization2).
void transition_image(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                      VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                      VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = src_stage;
    barrier.srcAccessMask = src_access;
    barrier.dstStageMask = dst_stage;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                .baseMipLevel = 0,
                                .levelCount = 1,
                                .baseArrayLayer = 0,
                                .layerCount = 1};

    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.imageMemoryBarrierCount = 1;
    dependency.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dependency);
}

} // namespace

struct Renderer::Impl {
    const Window* window = nullptr;
    rhi::Device device;
    std::optional<rhi::Swapchain> swapchain;
    bool vsync = true;
    bool swapchain_stale = false;

    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    VkFence frame_fence = VK_NULL_HANDLE;
    VkSemaphore image_acquired = VK_NULL_HANDLE;
    /// One per swapchain image: presentation may still hold an image's semaphore after
    /// its fence signalled, so it can only be reused when that image comes round again.
    std::vector<VkSemaphore> render_finished;

    u64 frames_presented = 0;
    u32 swapchain_rebuilds = 0;

    explicit Impl(rhi::Device&& created) noexcept
        : device(std::move(created)) {}
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    ~Impl() {
        const VkDevice vk = device.device();
        if (vk == VK_NULL_HANDLE) {
            return;
        }
        device.wait_idle();
        destroy_present_semaphores();
        if (image_acquired != VK_NULL_HANDLE) {
            vkDestroySemaphore(vk, image_acquired, nullptr);
        }
        if (frame_fence != VK_NULL_HANDLE) {
            vkDestroyFence(vk, frame_fence, nullptr);
        }
        if (command_pool != VK_NULL_HANDLE) {
            vkDestroyCommandPool(vk, command_pool, nullptr);
        }
        swapchain.reset(); // before the device
    }

    [[nodiscard]] Result<void> create_frame_resources();
    [[nodiscard]] Result<void> create_present_semaphores();
    void destroy_present_semaphores() noexcept;
    [[nodiscard]] Result<void> rebuild_swapchain(ivec2 pixels);
    void record_clear(VkImage image, VkImageView view, VkExtent2D extent, const vec4& color);
};

Result<void> Renderer::Impl::create_frame_resources() {
    const VkDevice vk = device.device();

    VkCommandPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool_info.queueFamilyIndex = device.graphics_queue().family;
    if (const VkResult r = vkCreateCommandPool(vk, &pool_info, nullptr, &command_pool);
        r != VK_SUCCESS) {
        return rhi::vk_fail("vkCreateCommandPool", r);
    }
    device.set_debug_name(command_pool, "Frame command pool");

    VkCommandBufferAllocateInfo alloc_info{};
    alloc_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc_info.commandPool = command_pool;
    alloc_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc_info.commandBufferCount = 1;
    if (const VkResult r = vkAllocateCommandBuffers(vk, &alloc_info, &command_buffer);
        r != VK_SUCCESS) {
        return rhi::vk_fail("vkAllocateCommandBuffers", r);
    }
    device.set_debug_name(command_buffer, "Frame commands");

    VkFenceCreateInfo fence_info{};
    fence_info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT; // the first frame has nothing to wait for
    if (const VkResult r = vkCreateFence(vk, &fence_info, nullptr, &frame_fence); r != VK_SUCCESS) {
        return rhi::vk_fail("vkCreateFence", r);
    }
    device.set_debug_name(frame_fence, "Frame fence");

    VkSemaphoreCreateInfo semaphore_info{};
    semaphore_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (const VkResult r = vkCreateSemaphore(vk, &semaphore_info, nullptr, &image_acquired);
        r != VK_SUCCESS) {
        return rhi::vk_fail("vkCreateSemaphore", r);
    }
    device.set_debug_name(image_acquired, "Image acquired");
    return create_present_semaphores();
}

Result<void> Renderer::Impl::create_present_semaphores() {
    VkSemaphoreCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (u32 i = 0; i < swapchain->image_count(); ++i) {
        VkSemaphore semaphore = VK_NULL_HANDLE;
        if (const VkResult r = vkCreateSemaphore(device.device(), &info, nullptr, &semaphore);
            r != VK_SUCCESS) {
            return rhi::vk_fail("vkCreateSemaphore", r);
        }
        device.set_debug_name(semaphore, std::format("Render finished {}", i));
        render_finished.push_back(semaphore);
    }
    return {};
}

void Renderer::Impl::destroy_present_semaphores() noexcept {
    for (const VkSemaphore semaphore : render_finished) {
        vkDestroySemaphore(device.device(), semaphore, nullptr);
    }
    render_finished.clear();
}

Result<void> Renderer::Impl::rebuild_swapchain(ivec2 pixels) {
    auto rebuilt = swapchain->recreate({.width = static_cast<u32>(pixels.x),
                                        .height = static_cast<u32>(pixels.y),
                                        .vsync = vsync});
    if (!rebuilt) {
        return rebuilt;
    }
    ++swapchain_rebuilds;
    swapchain_stale = false;
    // recreate() idled the GPU, so no semaphore is in use.
    destroy_present_semaphores();
    return create_present_semaphores();
}

void Renderer::Impl::record_clear(VkImage image, VkImageView view, VkExtent2D extent,
                                  const vec4& color) {
    const VkCommandBuffer cmd = command_buffer;
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    PLATO_VK_VERIFY(vkBeginCommandBuffer(cmd, &begin));

    // The previous contents are discarded (UNDEFINED). The wait on the acquire semaphore
    // happens at COLOR_ATTACHMENT_OUTPUT, so the transition is ordered after it.
    transition_image(
        cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_NONE,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

    VkRenderingAttachmentInfo attachment{};
    attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    attachment.imageView = view;
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.clearValue.color = {{color.r, color.g, color.b, 1.0F}};

    VkRenderingInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea = {.offset = {0, 0}, .extent = extent};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &attachment;
    vkCmdBeginRendering(cmd, &rendering);
    // Geometry goes here from Phase 1.4.
    vkCmdEndRendering(cmd);

    transition_image(
        cmd, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);

    PLATO_VK_VERIFY(vkEndCommandBuffer(cmd));
}

Result<Renderer> Renderer::create(const Window& window, RendererDesc desc) {
    desc.device.window = &window;
    auto device = rhi::Device::create(desc.device);
    if (!device) {
        return std::unexpected(device.error());
    }

    auto impl = std::make_unique<Impl>(std::move(*device));
    impl->window = &window;
    impl->vsync = desc.vsync;

    const ivec2 pixels = window.size_in_pixels();
    auto swapchain = rhi::Swapchain::create(impl->device, {.width = static_cast<u32>(pixels.x),
                                                           .height = static_cast<u32>(pixels.y),
                                                           .vsync = desc.vsync});
    if (!swapchain) {
        return std::unexpected(swapchain.error());
    }
    impl->swapchain.emplace(std::move(*swapchain));

    if (auto created = impl->create_frame_resources(); !created) {
        return std::unexpected(created.error());
    }
    return Renderer(std::move(impl));
}

Renderer::Renderer(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
Renderer::~Renderer() = default;
Renderer::Renderer(Renderer&& other) noexcept = default;
Renderer& Renderer::operator=(Renderer&& other) noexcept = default;

Result<FrameStatus> Renderer::draw_clear(const vec4& color) {
    Impl& r = *impl_;
    const VkDevice vk = r.device.device();

    // 1. Wait until the GPU has finished the previous frame (one frame in flight).
    if (const VkResult res = vkWaitForFences(vk, 1, &r.frame_fence, VK_TRUE, UINT64_MAX);
        res != VK_SUCCESS) {
        return rhi::vk_fail("vkWaitForFences", res);
    }

    // 2. Keep the swapchain matching the window. A minimized window has no pixels.
    const ivec2 pixels = r.window->size_in_pixels();
    if (pixels.x <= 0 || pixels.y <= 0) {
        return FrameStatus::Skipped;
    }
    const VkExtent2D extent = r.swapchain->extent();
    if (r.swapchain_stale || static_cast<u32>(pixels.x) != extent.width ||
        static_cast<u32>(pixels.y) != extent.height) {
        if (auto rebuilt = r.rebuild_swapchain(pixels); !rebuilt) {
            return std::unexpected(rebuilt.error());
        }
    }

    // 3. Get an image. Out of date: rebuild next frame, draw nothing now.
    auto acquired = r.swapchain->acquire(r.image_acquired);
    if (!acquired) {
        return std::unexpected(acquired.error());
    }
    if (acquired->status == rhi::SwapchainStatus::OutOfDate) {
        r.swapchain_stale = true;
        return FrameStatus::Skipped;
    }
    r.swapchain_stale = acquired->status == rhi::SwapchainStatus::Suboptimal;
    const u32 index = acquired->index;

    // 4. Record. Reset the fence only now that work is certain to be submitted, or a
    //    skipped frame would leave it unsignalled and the next wait would hang.
    PLATO_VK_VERIFY(vkResetFences(vk, 1, &r.frame_fence));
    PLATO_VK_VERIFY(vkResetCommandPool(vk, r.command_pool, 0));
    r.record_clear(r.swapchain->images()[index], r.swapchain->image_views()[index],
                   r.swapchain->extent(), color);

    // 5. Submit: wait for the image, signal "render finished" for present, and the fence.
    VkSemaphoreSubmitInfo wait{};
    wait.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    wait.semaphore = r.image_acquired;
    wait.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSemaphoreSubmitInfo signal{};
    signal.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signal.semaphore = r.render_finished[index];
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo commands{};
    commands.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    commands.commandBuffer = r.command_buffer;

    VkSubmitInfo2 submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.waitSemaphoreInfoCount = 1;
    submit.pWaitSemaphoreInfos = &wait;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &commands;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos = &signal;
    if (const VkResult res =
            vkQueueSubmit2(r.device.graphics_queue().queue, 1, &submit, r.frame_fence);
        res != VK_SUCCESS) {
        return rhi::vk_fail("vkQueueSubmit2", res);
    }

    // 6. Present.
    auto presented =
        r.swapchain->present(r.device.present_queue().queue, r.render_finished[index], index);
    if (!presented) {
        return std::unexpected(presented.error());
    }
    if (*presented != rhi::SwapchainStatus::Ok) {
        r.swapchain_stale = true;
    }
    ++r.frames_presented;
    return FrameStatus::Presented;
}

const rhi::Device& Renderer::device() const noexcept {
    return impl_->device;
}
u64 Renderer::frames_presented() const noexcept {
    return impl_->frames_presented;
}
u32 Renderer::swapchain_rebuilds() const noexcept {
    return impl_->swapchain_rebuilds;
}

} // namespace plato::render
