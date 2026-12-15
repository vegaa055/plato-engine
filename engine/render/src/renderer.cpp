#include <plato/core/log.hpp>
#include <plato/core/time.hpp>
#include <plato/platform/window.hpp>
#include <plato/render/renderer.hpp>
#include <plato/render/shader_library.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/swapchain.hpp>
#include <plato/rhi/timeline.hpp>

#include <algorithm>
#include <format>
#include <optional>
#include <utility>
#include <vector>

#include "background_pass.hpp"

namespace plato::render {
namespace {

constexpr u32 max_frames_in_flight = 4;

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

Result<VkSemaphore> create_binary_semaphore(const rhi::Device& device, std::string_view name) {
    VkSemaphoreCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkSemaphore semaphore = VK_NULL_HANDLE;
    if (const VkResult r = vkCreateSemaphore(device.device(), &info, nullptr, &semaphore);
        r != VK_SUCCESS) {
        return rhi::vk_fail("vkCreateSemaphore", r);
    }
    device.set_debug_name(semaphore, name);
    return semaphore;
}

/// Everything one frame in flight owns. Reused once the GPU passes `submitted`.
struct FrameSlot {
    VkCommandPool command_pool = VK_NULL_HANDLE;
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    /// Signalled by acquire, waited on by this slot's submission.
    VkSemaphore image_acquired = VK_NULL_HANDLE;
    /// Timeline value of this slot's last submission (0 = never used).
    u64 submitted = 0;
};

} // namespace

struct Renderer::Impl {
    // Declaration order matters for destruction: the device goes last.
    rhi::Device device;
    const Window* window = nullptr;
    std::optional<rhi::Swapchain> swapchain;
    std::optional<rhi::Timeline> timeline;
    rhi::DeletionQueue deletions;
    std::optional<ShaderLibrary> shaders;
    /// Empty when the background shader is missing: frames are then a plain clear.
    std::optional<BackgroundPass> background;
    std::vector<FrameSlot> frames;
    /// One per swapchain image: presentation may hold an image's semaphore after the
    /// frame that signalled it finished, so it is reused only when that image is
    /// acquired again.
    std::vector<VkSemaphore> render_finished;

    bool vsync = true;
    bool swapchain_stale = false;
    u64 frame_counter = 0;
    RendererStats stats;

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
        deletions.flush();
        background.reset();
        shaders.reset();
        for (const VkSemaphore semaphore : render_finished) {
            vkDestroySemaphore(vk, semaphore, nullptr);
        }
        for (const FrameSlot& frame : frames) {
            if (frame.image_acquired != VK_NULL_HANDLE) {
                vkDestroySemaphore(vk, frame.image_acquired, nullptr);
            }
            if (frame.command_pool != VK_NULL_HANDLE) {
                vkDestroyCommandPool(vk, frame.command_pool, nullptr);
            }
        }
        timeline.reset();
        swapchain.reset();
    }

    [[nodiscard]] Result<void> create_frame_slots(u32 count);
    [[nodiscard]] Result<void> create_present_semaphores();
    [[nodiscard]] Result<void> rebuild_swapchain(ivec2 pixels);
    void reload_shaders();
    void record(const FrameSlot& frame, u32 image_index, const FrameView& view) const;
    [[nodiscard]] Result<void> submit(FrameSlot& frame, u32 image_index);
};

Result<void> Renderer::Impl::create_frame_slots(u32 count) {
    const VkDevice vk = device.device();
    frames.resize(count);
    for (u32 i = 0; i < count; ++i) {
        FrameSlot& frame = frames[i];

        VkCommandPoolCreateInfo pool_info{};
        pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT; // reset every frame
        pool_info.queueFamilyIndex = device.graphics_queue().family;
        if (const VkResult r = vkCreateCommandPool(vk, &pool_info, nullptr, &frame.command_pool);
            r != VK_SUCCESS) {
            return rhi::vk_fail("vkCreateCommandPool", r);
        }
        device.set_debug_name(frame.command_pool, std::format("Frame {} command pool", i));

        VkCommandBufferAllocateInfo alloc_info{};
        alloc_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        alloc_info.commandPool = frame.command_pool;
        alloc_info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc_info.commandBufferCount = 1;
        if (const VkResult r = vkAllocateCommandBuffers(vk, &alloc_info, &frame.command_buffer);
            r != VK_SUCCESS) {
            return rhi::vk_fail("vkAllocateCommandBuffers", r);
        }
        device.set_debug_name(frame.command_buffer, std::format("Frame {} commands", i));

        auto semaphore = create_binary_semaphore(device, std::format("Frame {} image acquired", i));
        if (!semaphore) {
            return std::unexpected(semaphore.error());
        }
        frame.image_acquired = *semaphore;
    }
    return {};
}

Result<void> Renderer::Impl::create_present_semaphores() {
    for (u32 i = 0; i < swapchain->image_count(); ++i) {
        auto semaphore = create_binary_semaphore(device, std::format("Render finished {}", i));
        if (!semaphore) {
            return std::unexpected(semaphore.error());
        }
        render_finished.push_back(*semaphore);
    }
    return {};
}

Result<void> Renderer::Impl::rebuild_swapchain(ivec2 pixels) {
    // Anything submitted so far may still use the old swapchain and its semaphores.
    // The extra frames of margin cover presentation, which the timeline does not track.
    const u64 safe_after = timeline->last_submitted() + u64{stats.frames_in_flight};

    const VkDevice vk = device.device();
    deletions.push(safe_after, [vk, semaphores = std::move(render_finished)] {
        for (const VkSemaphore semaphore : semaphores) {
            vkDestroySemaphore(vk, semaphore, nullptr);
        }
    });
    render_finished.clear();

    auto rebuilt = swapchain->recreate(
        {.width = static_cast<u32>(pixels.x), .height = static_cast<u32>(pixels.y), .vsync = vsync},
        deletions, safe_after);
    if (!rebuilt) {
        return rebuilt;
    }
    ++stats.swapchain_rebuilds;
    swapchain_stale = false;
    return create_present_semaphores();
}

void Renderer::Impl::reload_shaders() {
    const std::vector<std::string> changed = shaders->poll();
    const bool shader_changed = std::ranges::contains(changed, std::string("background"));
    const bool format_changed = background && background->format() != swapchain->format();
    if (!background || (!shader_changed && !format_changed)) {
        return;
    }
    // Frames already submitted may still be using the old pipeline.
    if (auto rebuilt =
            background->rebuild(swapchain->format(), deletions, timeline->last_submitted());
        !rebuilt) {
        ++stats.failed_shader_reloads;
        PLATO_LOG_ERROR("Background pipeline not rebuilt; keeping the previous one: {}",
                        rebuilt.error());
        return;
    }
    if (shader_changed) {
        ++stats.shader_reloads;
    }
}

void Renderer::Impl::record(const FrameSlot& frame, u32 image_index, const FrameView& view) const {
    const vec4& color = view.background_color;
    const VkCommandBuffer cmd = frame.command_buffer;
    const VkImage image = swapchain->images()[image_index];
    const VkExtent2D extent = swapchain->extent();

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
    attachment.imageView = swapchain->image_views()[image_index];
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
    if (background) {
        background->record(cmd, extent, view);
    }
    // Geometry goes here from Phase 1.4.
    vkCmdEndRendering(cmd);

    transition_image(
        cmd, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);

    PLATO_VK_VERIFY(vkEndCommandBuffer(cmd));
}

Result<void> Renderer::Impl::submit(FrameSlot& frame, u32 image_index) {
    VkSemaphoreSubmitInfo waits{};
    waits.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    waits.semaphore = frame.image_acquired;
    waits.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

    const u64 value = timeline->next_value();
    VkSemaphoreSubmitInfo signals[2]{};
    signals[0].sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signals[0].semaphore = render_finished[image_index]; // for present
    signals[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    signals[1] = timeline->signal_info(value, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);

    VkCommandBufferSubmitInfo commands{};
    commands.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    commands.commandBuffer = frame.command_buffer;

    VkSubmitInfo2 submit_info{};
    submit_info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit_info.waitSemaphoreInfoCount = 1;
    submit_info.pWaitSemaphoreInfos = &waits;
    submit_info.commandBufferInfoCount = 1;
    submit_info.pCommandBufferInfos = &commands;
    submit_info.signalSemaphoreInfoCount = 2;
    submit_info.pSignalSemaphoreInfos = signals;
    if (const VkResult r =
            vkQueueSubmit2(device.graphics_queue().queue, 1, &submit_info, VK_NULL_HANDLE);
        r != VK_SUCCESS) {
        return rhi::vk_fail("vkQueueSubmit2", r);
    }
    frame.submitted = value;
    return {};
}

Result<Renderer> Renderer::create(const Window& window, RendererDesc desc) {
    if (desc.frames_in_flight < 1 || desc.frames_in_flight > max_frames_in_flight) {
        return fail(ErrorCode::InvalidArgument, "frames_in_flight must be 1-{}, got {}",
                    max_frames_in_flight, desc.frames_in_flight);
    }
    desc.device.window = &window;
    auto device = rhi::Device::create(desc.device);
    if (!device) {
        return std::unexpected(device.error());
    }

    auto impl = std::make_unique<Impl>(std::move(*device));
    impl->window = &window;
    impl->vsync = desc.vsync;
    impl->stats.frames_in_flight = desc.frames_in_flight;

    auto timeline = rhi::Timeline::create(impl->device, "Frame timeline");
    if (!timeline) {
        return std::unexpected(timeline.error());
    }
    impl->timeline.emplace(std::move(*timeline));

    const ivec2 pixels = window.size_in_pixels();
    auto swapchain = rhi::Swapchain::create(impl->device, {.width = static_cast<u32>(pixels.x),
                                                           .height = static_cast<u32>(pixels.y),
                                                           .vsync = desc.vsync});
    if (!swapchain) {
        return std::unexpected(swapchain.error());
    }
    impl->swapchain.emplace(std::move(*swapchain));

    if (auto created = impl->create_frame_slots(desc.frames_in_flight); !created) {
        return std::unexpected(created.error());
    }
    if (auto created = impl->create_present_semaphores(); !created) {
        return std::unexpected(created.error());
    }

    auto shaders = ShaderLibrary::create(
        impl->device, {.directory = desc.shader_directory, .hot_reload = desc.shader_hot_reload});
    if (!shaders) {
        return std::unexpected(shaders.error());
    }
    impl->shaders.emplace(std::move(*shaders));
    auto background =
        BackgroundPass::create(impl->device, *impl->shaders, impl->swapchain->format());
    if (background) {
        impl->background.emplace(std::move(*background));
    } else {
        // Not fatal: a build without the Vulkan SDK has no compiled shaders.
        PLATO_LOG_WARN("No background ({}); frames will be a plain clear", background.error());
    }
    PLATO_LOG_INFO("Renderer ready: {} frames in flight, shaders from {}", desc.frames_in_flight,
                   impl->shaders->directory().string());
    return Renderer(std::move(impl));
}

Renderer::Renderer(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
Renderer::~Renderer() = default;
Renderer::Renderer(Renderer&& other) noexcept = default;
Renderer& Renderer::operator=(Renderer&& other) noexcept = default;

Result<FrameStatus> Renderer::draw(const FrameView& view) {
    Impl& r = *impl_;
    FrameSlot& frame = r.frames[r.frame_counter % r.frames.size()];
    ++r.frame_counter;

    // 1. Wait until the GPU has finished the last frame that used this slot. With two
    //    slots, that is the frame before last: the GPU keeps working on the previous one.
    const Stopwatch wait_timer;
    if (auto waited = r.timeline->wait(frame.submitted); !waited) {
        return std::unexpected(waited.error());
    }
    r.stats.gpu_wait_ms = wait_timer.elapsed_seconds() * 1000.0;

    // 2. Destroy whatever the GPU has finished with.
    auto completed = r.timeline->completed();
    if (!completed) {
        return std::unexpected(completed.error());
    }
    r.deletions.collect(*completed);
    r.reload_shaders();

    // 3. A minimized window has no surface to draw to: draw nothing, rebuild nothing.
    const ivec2 pixels = r.window->size_in_pixels();
    if (r.window->minimized() || pixels.x <= 0 || pixels.y <= 0) {
        ++r.stats.frames_skipped;
        return FrameStatus::Skipped;
    }

    // 4. Keep the swapchain matching the window and the vsync setting.
    const VkExtent2D extent = r.swapchain->extent();
    if (r.swapchain_stale || static_cast<u32>(pixels.x) != extent.width ||
        static_cast<u32>(pixels.y) != extent.height) {
        if (auto rebuilt = r.rebuild_swapchain(pixels); !rebuilt) {
            return std::unexpected(rebuilt.error());
        }
    }

    // 5. Get an image. Out of date: rebuild next frame, draw nothing now.
    auto acquired = r.swapchain->acquire(frame.image_acquired);
    if (!acquired) {
        return std::unexpected(acquired.error());
    }
    if (acquired->status == rhi::SwapchainStatus::OutOfDate) {
        r.swapchain_stale = true;
        ++r.stats.frames_skipped;
        return FrameStatus::Skipped;
    }
    r.swapchain_stale = acquired->status == rhi::SwapchainStatus::Suboptimal;
    const u32 index = acquired->index;

    // 6. Record into this slot's pool (the GPU is done with it) and submit.
    PLATO_VK_VERIFY(vkResetCommandPool(r.device.device(), frame.command_pool, 0));
    r.record(frame, index, view);
    if (auto submitted = r.submit(frame, index); !submitted) {
        return std::unexpected(submitted.error());
    }

    // 7. Present.
    auto presented =
        r.swapchain->present(r.device.present_queue().queue, r.render_finished[index], index);
    if (!presented) {
        return std::unexpected(presented.error());
    }
    if (*presented != rhi::SwapchainStatus::Ok) {
        r.swapchain_stale = true;
    }
    ++r.stats.frames_presented;
    return FrameStatus::Presented;
}

void Renderer::set_vsync(bool vsync) noexcept {
    if (impl_->vsync != vsync) {
        impl_->vsync = vsync;
        impl_->swapchain_stale = true;
    }
}

bool Renderer::vsync() const noexcept {
    return impl_->vsync;
}

const rhi::Device& Renderer::device() const noexcept {
    return impl_->device;
}

RendererStats Renderer::stats() const noexcept {
    RendererStats stats = impl_->stats;
    stats.pending_deletions = impl_->deletions.size();
    // Compile errors are counted by the library; pipeline rejections here.
    stats.failed_shader_reloads += impl_->shaders->failed_reloads();
    return stats;
}

} // namespace plato::render
