#include <plato/core/log.hpp>
#include <plato/core/profile.hpp>
#include <plato/core/time.hpp>
#include <plato/platform/window.hpp>
#include <plato/render/renderer.hpp>
#include <plato/render/shader_library.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/swapchain.hpp>
#include <plato/rhi/timeline.hpp>
#include <plato/rhi/upload.hpp>

#include <algorithm>
#include <cstring>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "barriers.hpp"
#include "debug_pass.hpp"
#include "mesh_pass.hpp"
#include "particle_pass.hpp"
#include "shadow_cascades.hpp"
#include "shadow_pass.hpp"
#include "sky_pass.hpp"
#include "terrain_pass.hpp"

namespace plato::render {
namespace {

/// The push constants of shaders/fade.slang.
struct FadeConstants {
    f32 amount = 0.0F;
};

constexpr u32 max_frames_in_flight = 4;

/// 32-bit float depth: every desktop GPU renders to it, and reverse-Z needs the float.
constexpr VkFormat depth_format = VK_FORMAT_D32_SFLOAT;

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
    /// This frame's lights, materials and instances, read by the mesh shaders. Written
    /// only once the GPU is done with the slot's previous frame.
    rhi::Buffer mesh_data;
    rhi::Buffer debug_data;   ///< this frame's debug line vertices
    rhi::Buffer terrain_data; ///< this frame's terrain: which patches, seen from where
    /// A capture's pixels, copied from the swapchain image by this slot's last frame.
    rhi::Buffer capture;
    bool capture_pending = false;
    VkExtent2D capture_extent{};
    bool capture_bgra = false;
};

/// Whether a swapchain format can be captured, and whether it is BGRA (else RGBA).
std::optional<bool> capture_bgra(VkFormat format) noexcept {
    switch (format) {
    case VK_FORMAT_B8G8R8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM: return true;
    case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_R8G8B8A8_UNORM: return false;
    default: return std::nullopt;
    }
}

} // namespace

struct Renderer::Impl {
    // Declaration order matters for destruction: the device goes last.
    rhi::Device device;
    const Window* window = nullptr;
    std::optional<rhi::Swapchain> swapchain;
    std::optional<rhi::Timeline> timeline;
    rhi::DeletionQueue deletions;
    rhi::StagingUploader uploader;
    std::optional<ShaderLibrary> shaders;
    /// Empty when their shaders are missing: frames are then a plain clear.
    std::optional<SkyPass> sky;
    std::optional<ShadowPass> shadow_pass; ///< the mesh pass needs it (its set 0)
    std::optional<MeshPass> mesh_pass;
    std::optional<TerrainPass> terrain_pass; ///< needs the shadow pass too
    std::optional<ParticlePass> particle_pass;
    std::optional<DebugPass> debug_pass;
    std::optional<ShaderPipeline> fade; ///< FrameView::fade
    MeshStore meshes;
    TerrainStore terrain;
    MaterialStore materials;
    MaterialHandle default_material;
    /// One depth buffer, shared by the frames in flight (they run in order on one
    /// queue, and each frame clears it). Resized with the swapchain; empty while the
    /// swapchain is (the window has no area).
    std::optional<rhi::Image> depth;
    rhi::GpuProfiler profiler;
    std::vector<FrameSlot> frames;
    /// One per swapchain image: presentation may hold an image's semaphore after the
    /// frame that signalled it finished, so it is reused only when that image is
    /// acquired again.
    std::vector<VkSemaphore> render_finished;

    bool vsync = true;
    bool swapchain_stale = false;
    u32 shadow_size = 0; ///< RendererDesc::shadow_map_size: 0 means no shadows
    bool capture_requested = false;
    std::optional<Capture> capture_ready;
    u64 frame_counter = 0;
    RendererStats stats;

    explicit Impl(rhi::Device&& created) noexcept
        : device(std::move(created))
        , uploader(device) {}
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
        uploader.clear();
        meshes.clear();
        terrain.clear();
        for (FrameSlot& frame : frames) {
            frame.mesh_data = {};
            frame.debug_data = {};
            frame.terrain_data = {};
            frame.capture = {};
        }
        depth.reset();
        profiler = {};
        debug_pass.reset();
        fade.reset();
        particle_pass.reset();
        terrain_pass.reset();
        mesh_pass.reset();
        shadow_pass.reset();
        sky.reset();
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
    [[nodiscard]] Result<void> create_depth_buffer();
    [[nodiscard]] Result<void> rebuild_swapchain(ivec2 pixels);
    void reload_shaders();
    void record(FrameSlot& frame, u32 slot, u32 image_index, const FrameView& view);
    /// Copy the swapchain image into the slot's capture buffer (layout TRANSFER_SRC).
    void record_capture(FrameSlot& frame, VkCommandBuffer cmd, VkImage image);
    /// A finished capture's pixels, out of the slot's buffer.
    void collect_capture(FrameSlot& frame);
    void collect_gpu_timings(u32 slot);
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

Result<void> Renderer::Impl::create_depth_buffer() {
    auto image = rhi::Image::create(device, {.name = "Depth",
                                             .extent = swapchain->extent(),
                                             .format = depth_format,
                                             .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                             .aspect = VK_IMAGE_ASPECT_DEPTH_BIT});
    if (!image) {
        return std::unexpected(image.error());
    }
    depth.emplace(std::move(*image));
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

    // The depth buffer follows the swapchain's size. Only submitted frames use the old
    // one (presentation never touches it).
    if (depth) {
        deletions.push(timeline->last_submitted(),
                       [old = std::move(*depth)]() mutable { old = {}; });
        depth.reset();
    }

    auto rebuilt = swapchain->recreate(
        {.width = static_cast<u32>(pixels.x), .height = static_cast<u32>(pixels.y), .vsync = vsync},
        deletions, safe_after);
    if (!rebuilt) {
        return rebuilt;
    }
    if (!swapchain->ready()) {
        return {}; // the surface has no area after all; the next frame tries again
    }
    ++stats.swapchain_rebuilds;
    swapchain_stale = false;

    if (auto created = create_depth_buffer(); !created) {
        return created;
    }
    return create_present_semaphores();
}

void Renderer::Impl::reload_shaders() {
    const std::vector<std::string> changed = shaders->poll();
    // Pipelines with formats of their own (the sky bake, shadow casters) are rebuilt
    // only when their shader changes.
    std::vector<ShaderPipeline*> fixed;
    if (sky) {
        fixed.push_back(&sky->bake_pipeline());
    }
    if (shadow_pass) {
        fixed.push_back(&shadow_pass->pipeline());
    }
    for (ShaderPipeline* pipeline : fixed) {
        if (!std::ranges::contains(changed, pipeline->shader_name())) {
            continue;
        }
        if (auto rebuilt = pipeline->rebuild(pipeline->color_format(), pipeline->depth_format(),
                                             deletions, timeline->last_submitted());
            !rebuilt) {
            ++stats.failed_shader_reloads;
            PLATO_LOG_ERROR("Pipeline for '{}' not rebuilt; keeping the previous one: {}",
                            pipeline->shader_name(), rebuilt.error());
        } else {
            ++stats.shader_reloads;
        }
    }

    std::vector<ShaderPipeline*> pipelines;
    if (sky) {
        pipelines.push_back(&sky->background());
        pipelines.push_back(&sky->stars());
    }
    if (mesh_pass) {
        std::ranges::copy(mesh_pass->pipelines(), std::back_inserter(pipelines));
    }
    if (terrain_pass) {
        pipelines.push_back(&terrain_pass->pipeline());
    }
    if (particle_pass) {
        pipelines.push_back(&particle_pass->pipeline());
    }
    if (debug_pass) {
        pipelines.push_back(&debug_pass->tested());
        pipelines.push_back(&debug_pass->overlay());
    }
    if (fade) {
        pipelines.push_back(&*fade);
    }
    for (ShaderPipeline* pipeline : pipelines) {
        const bool shader_changed = std::ranges::contains(changed, pipeline->shader_name());
        const bool format_changed = pipeline->color_format() != swapchain->format();
        if (!shader_changed && !format_changed) {
            continue;
        }
        // Frames already submitted may still be using the old pipeline.
        if (auto rebuilt = pipeline->rebuild(swapchain->format(), depth_format, deletions,
                                             timeline->last_submitted());
            !rebuilt) {
            ++stats.failed_shader_reloads;
            PLATO_LOG_ERROR("Pipeline for '{}' not rebuilt; keeping the previous one: {}",
                            pipeline->shader_name(), rebuilt.error());
            continue;
        }
        if (shader_changed) {
            ++stats.shader_reloads;
        }
    }
}

void Renderer::Impl::collect_gpu_timings(u32 slot) {
    if (!profiler.collect(slot)) {
        return;
    }
    stats.gpu_frame_ms = profiler.frame_ms();
    stats.gpu_zones.assign(profiler.zones().begin(), profiler.zones().end());
    PLATO_PROFILE_PLOT("GPU frame (ms)", stats.gpu_frame_ms);
}

void Renderer::Impl::record(FrameSlot& frame, u32 slot, u32 image_index, const FrameView& view) {
    PLATO_PROFILE_ZONE("Renderer::record");
    const vec3& color = view.sky.background_color;
    const VkCommandBuffer cmd = frame.command_buffer;
    const VkImage image = swapchain->images()[image_index];
    const VkExtent2D extent = swapchain->extent();

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    PLATO_VK_VERIFY(vkBeginCommandBuffer(cmd, &begin));
    profiler.begin_frame(cmd, slot);

    // New stars join the uploads; the old ones may be in use until the last submission.
    if (sky) {
        if (auto updated = sky->update_stars(view, uploader, deletions, timeline->last_submitted());
            !updated) {
            PLATO_LOG_ERROR("Stars not generated: {}", updated.error());
        }
        stats.stars = sky->star_count();
    }
    // New meshes' data first, so this frame can draw them. The staging buffers are
    // freed once this submission (the next timeline value) completes.
    if (!uploader.empty()) {
        const rhi::GpuScope scope(device, &profiler, cmd, "Uploads");
        uploader.record(cmd, deletions, timeline->last_submitted() + 1);
    }
    if (sky) {
        sky->bake(cmd, view.sky);
        stats.sky_bakes = sky->bakes();
    }

    // The frame's mesh data, then the sun's shadow map from it.
    const f32 aspect = static_cast<f32>(extent.width) / static_cast<f32>(extent.height);
    const u32 map_size = shadow_pass ? shadow_pass->map_size() : 0;
    const CascadeSet cascades =
        shadow_size > 0 ? fit_cascades(view.camera, aspect, view.lighting, map_size) : CascadeSet{};
    MeshPassStats drawn;
    stats.shadow_draws = 0;
    stats.shadow_cascades = cascades.count;
    if (mesh_pass) {
        if (auto prepared =
                mesh_pass->prepare(extent, view, meshes, materials, default_material, cascades,
                                   cascades.count > 0 ? map_size : 0, frame.mesh_data)) {
            drawn = *prepared;
        } else {
            PLATO_LOG_ERROR("Meshes not drawn: {}", prepared.error());
        }
        const rhi::GpuScope scope(device, &profiler, cmd, "Shadows");
        stats.shadow_draws = shadow_pass->record(cmd, cascades, *mesh_pass, meshes);
    }

    // The previous contents are discarded (UNDEFINED). The wait on the acquire semaphore
    // happens at COLOR_ATTACHMENT_OUTPUT, so the transition is ordered after it.
    transition_image(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_NONE,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    // The depth buffer is cleared each frame, but the previous frame may still be
    // writing it: wait for those writes, then discard.
    constexpr VkPipelineStageFlags2 depth_stages =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    transition_image(cmd, depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, depth_stages,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, depth_stages,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

    VkRenderingAttachmentInfo color_attachment{};
    color_attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color_attachment.imageView = swapchain->image_views()[image_index];
    color_attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color_attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color_attachment.clearValue.color = {{color.r, color.g, color.b, 1.0F}};

    VkRenderingAttachmentInfo depth_attachment{};
    depth_attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depth_attachment.imageView = depth->view();
    depth_attachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depth_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_attachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth_attachment.clearValue.depthStencil = {.depth = 0.0F, .stencil = 0}; // reverse-Z: far

    VkRenderingInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea = {.offset = {0, 0}, .extent = extent};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &color_attachment;
    rendering.pDepthAttachment = &depth_attachment;
    vkCmdBeginRendering(cmd, &rendering);

    const VkViewport viewport{.x = 0.0F,
                              .y = 0.0F,
                              .width = static_cast<f32>(extent.width),
                              .height = static_cast<f32>(extent.height),
                              .minDepth = 0.0F,
                              .maxDepth = 1.0F};
    const VkRect2D scissor{.offset = {0, 0}, .extent = extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    if (sky) {
        const rhi::GpuScope scope(device, &profiler, cmd, "Sky");
        sky->record_background(cmd, extent, view);
        sky->record_stars(cmd, extent, view);
    }
    stats.terrain_patches = 0;
    stats.terrain_triangles = 0;
    if (terrain_pass && !view.terrain.empty()) {
        const rhi::GpuScope scope(device, &profiler, cmd, "Terrain");
        if (auto patches = terrain_pass->record(cmd, extent, view, terrain, cascades,
                                                cascades.count > 0 ? map_size : 0,
                                                shadow_pass->set(), frame.terrain_data)) {
            stats.terrain_patches = patches->patches;
            stats.terrain_triangles = patches->triangles;
        } else {
            PLATO_LOG_ERROR("Terrain not drawn: {}", patches.error());
        }
    }
    if (mesh_pass && drawn.draws > 0) {
        const rhi::GpuScope scope(device, &profiler, cmd, "Meshes");
        mesh_pass->record(cmd, meshes, shadow_pass->set());
    }
    stats.draws = drawn.draws;
    stats.triangles = drawn.triangles;
    stats.pipeline_binds = drawn.pipeline_binds;
    stats.particles = 0;
    if (particle_pass && !view.particles.empty()) {
        const rhi::GpuScope scope(device, &profiler, cmd, "Particles");
        stats.particles = particle_pass->record(cmd, extent, view);
    }
    stats.debug_lines = 0;
    if (debug_pass && view.debug != nullptr) {
        const rhi::GpuScope scope(device, &profiler, cmd, "Debug lines");
        if (auto lines = debug_pass->record(cmd, extent, view, frame.debug_data)) {
            stats.debug_lines = *lines;
        } else {
            PLATO_LOG_ERROR("Debug lines not drawn: {}", lines.error());
        }
    }
    if (const FadeConstants constants{.amount = std::clamp(view.fade, 0.0F, 1.0F)};
        fade && constants.amount > 0.0F) {
        const rhi::GraphicsPipeline& pipeline = fade->pipeline();
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
        pipeline.push(cmd, &constants, sizeof(constants));
        vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    vkCmdEndRendering(cmd);

    // The overlay draws over the finished scene in a pass of its own: colour only,
    // loading what the scene drew. The barrier orders its blending after those writes.
    if (view.overlay != nullptr) {
        const rhi::GpuScope scope(device, &profiler, cmd, "Overlay");
        transition_image(
            cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        VkRenderingAttachmentInfo overlay_attachment = color_attachment;
        overlay_attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        VkRenderingInfo overlay_rendering = rendering;
        overlay_rendering.pColorAttachments = &overlay_attachment;
        overlay_rendering.pDepthAttachment = nullptr;
        vkCmdBeginRendering(cmd, &overlay_rendering);
        view.overlay->record({.cmd = cmd, .extent = extent, .format = swapchain->format()});
        vkCmdEndRendering(cmd);
    }

    if (capture_requested) {
        record_capture(frame, cmd, image);
    } else {
        transition_image(
            cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);
    }

    profiler.end_frame(cmd);
    PLATO_VK_VERIFY(vkEndCommandBuffer(cmd));
}

void Renderer::Impl::record_capture(FrameSlot& frame, VkCommandBuffer cmd, VkImage image) {
    const VkExtent2D extent = swapchain->extent();
    const u64 size = u64{extent.width} * extent.height * 4;
    if (frame.capture.size() < size) {
        auto buffer = rhi::Buffer::create(device, {.name = "Capture",
                                                   .size = size,
                                                   .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                   .memory = rhi::MemoryUsage::Readback});
        if (!buffer) {
            PLATO_LOG_ERROR("No capture: {}", buffer.error());
            capture_requested = false;
            transition_image(
                cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);
            return;
        }
        frame.capture = std::move(*buffer); // the slot's GPU work is done: safe to replace
    }
    transition_image(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                     VK_ACCESS_2_TRANSFER_READ_BIT);
    const VkBufferImageCopy region{.bufferOffset = 0,
                                   .bufferRowLength = 0, // tightly packed
                                   .bufferImageHeight = 0,
                                   .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                                        .mipLevel = 0,
                                                        .baseArrayLayer = 0,
                                                        .layerCount = 1},
                                   .imageOffset = {0, 0, 0},
                                   .imageExtent = {extent.width, extent.height, 1}};
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, frame.capture.handle(),
                           1, &region);
    transition_image(cmd, image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_COPY_BIT,
                     VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);
    // The copy's writes become visible to the host when the submission's timeline
    // value is reached, which collect_capture waits for.
    VkMemoryBarrier2 to_host{};
    to_host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    to_host.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    to_host.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    to_host.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    to_host.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &to_host;
    vkCmdPipelineBarrier2(cmd, &dependency);

    frame.capture_pending = true;
    frame.capture_extent = extent;
    frame.capture_bgra = capture_bgra(swapchain->format()).value_or(true);
    capture_requested = false;
}

void Renderer::Impl::collect_capture(FrameSlot& frame) {
    if (!frame.capture_pending) {
        return;
    }
    frame.capture_pending = false;
    const VkExtent2D extent = frame.capture_extent;
    Capture capture{.width = extent.width, .height = extent.height, .rgba = {}};
    const usize size = usize{extent.width} * extent.height * 4;
    capture.rgba.resize(size);
    const std::span<const std::byte> bytes = frame.capture.mapped();
    std::memcpy(capture.rgba.data(), bytes.data(), size);
    if (frame.capture_bgra) {
        for (usize i = 0; i < size; i += 4) {
            std::swap(capture.rgba[i], capture.rgba[i + 2]);
        }
    }
    for (usize i = 3; i < size; i += 4) {
        capture.rgba[i] = 255; // opaque, whatever the swapchain's alpha held
    }
    capture_ready = std::move(capture);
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
    // A window that starts minimized has no swapchain yet: the first frame drawn after
    // it gets a size builds the swapchain, its semaphores and the depth buffer, as after
    // any minimize.
    if (impl->swapchain->ready()) {
        if (auto created = impl->create_present_semaphores(); !created) {
            return std::unexpected(created.error());
        }
        if (auto created = impl->create_depth_buffer(); !created) {
            return std::unexpected(created.error());
        }
    } else {
        PLATO_LOG_INFO("The window has no area; the swapchain waits until it has one");
    }
    auto profiler = rhi::GpuProfiler::create(impl->device, desc.frames_in_flight);
    if (!profiler) {
        return std::unexpected(profiler.error());
    }
    impl->profiler = std::move(*profiler);
    if (!impl->profiler.enabled()) {
        PLATO_LOG_WARN("This GPU cannot time its graphics queue; GPU timings are off");
    }

    auto shaders = ShaderLibrary::create(
        impl->device, {.directory = desc.shader_directory, .hot_reload = desc.shader_hot_reload});
    if (!shaders) {
        return std::unexpected(shaders.error());
    }
    impl->shaders.emplace(std::move(*shaders));

    // Missing shaders are not fatal: a build without the Vulkan SDK has none.
    const VkFormat color_format = impl->swapchain->format();
    if (auto sky = SkyPass::create(impl->device, *impl->shaders, color_format, depth_format,
                                   std::max(desc.sky_size, 1U))) {
        impl->sky.emplace(std::move(*sky));
    } else {
        PLATO_LOG_WARN("No sky ({}); frames will be a plain clear", sky.error());
    }
    impl->shadow_size = desc.shadow_map_size;
    auto shadow_pass = ShadowPass::create(impl->device, *impl->shaders, desc.shadow_map_size);
    auto mesh_pass = MeshPass::create(impl->device, *impl->shaders, color_format, depth_format);
    if (shadow_pass && mesh_pass) {
        impl->shadow_pass.emplace(std::move(*shadow_pass));
        impl->mesh_pass.emplace(std::move(*mesh_pass));
    } else {
        PLATO_LOG_WARN("No mesh pipelines ({}); meshes will not be drawn",
                       !shadow_pass ? shadow_pass.error() : mesh_pass.error());
    }
    if (impl->shadow_pass) {
        if (auto terrain_pass = TerrainPass::create(impl->device, *impl->shaders, impl->uploader,
                                                    color_format, depth_format)) {
            impl->terrain_pass.emplace(std::move(*terrain_pass));
        } else {
            PLATO_LOG_WARN("No terrain pipeline ({}); terrain will not be drawn",
                           terrain_pass.error());
        }
    }
    if (auto particle_pass =
            ParticlePass::create(impl->device, *impl->shaders, color_format, depth_format)) {
        impl->particle_pass.emplace(std::move(*particle_pass));
    } else {
        PLATO_LOG_WARN("No particle pipeline ({}); particles will not be drawn",
                       particle_pass.error());
    }
    if (auto debug_pass =
            DebugPass::create(impl->device, *impl->shaders, color_format, depth_format)) {
        impl->debug_pass.emplace(std::move(*debug_pass));
    } else {
        PLATO_LOG_WARN("No debug line pipeline ({}); debug drawing is off", debug_pass.error());
    }
    if (auto fade = ShaderPipeline::create(impl->device, *impl->shaders,
                                           {.shader = "fade",
                                            .name = "Fade to black",
                                            .push_constant_size = sizeof(FadeConstants),
                                            .vertex_stride = 0,
                                            .vertex_attributes = {},
                                            .depth_test = false,
                                            .depth_write = false,
                                            .cull_mode = VK_CULL_MODE_NONE,
                                            .blend = rhi::BlendMode::Alpha},
                                           color_format, depth_format)) {
        impl->fade.emplace(std::move(*fade));
    } else {
        PLATO_LOG_WARN("No fade pipeline ({}); the picture will not fade", fade.error());
    }
    // The default material: white lambert, the look of meshes before materials.
    auto fallback = make_material({.shading = "lambert"}, "Default");
    if (!fallback) {
        return std::unexpected(std::move(fallback.error()));
    }
    impl->default_material = impl->materials.emplace(std::move(*fallback));
    PLATO_LOG_INFO("Renderer ready: {} frames in flight, shaders from {}", desc.frames_in_flight,
                   impl->shaders->directory().string());
    return Renderer(std::move(impl));
}

Result<> Renderer::request_capture() {
    Impl& r = *impl_;
    if (!r.swapchain->copyable() || !capture_bgra(r.swapchain->format())) {
        return fail(ErrorCode::Unsupported,
                    "the swapchain's images cannot be captured (format {}{})",
                    rhi::to_string(r.swapchain->format()),
                    r.swapchain->copyable() ? "" : ", no TRANSFER_SRC");
    }
    r.capture_requested = true;
    return {};
}

std::optional<Capture> Renderer::take_capture() {
    return std::exchange(impl_->capture_ready, std::nullopt);
}

Renderer::Renderer(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
Renderer::~Renderer() = default;
Renderer::Renderer(Renderer&& other) noexcept = default;
Renderer& Renderer::operator=(Renderer&& other) noexcept = default;

Result<MeshHandle> Renderer::create_mesh(const MeshData& mesh, std::string_view name) {
    if (mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size() % 3 != 0) {
        return fail(ErrorCode::InvalidArgument,
                    "mesh '{}' needs vertices and a multiple of 3 indices (has {} and {})", name,
                    mesh.vertices.size(), mesh.indices.size());
    }
    Impl& r = *impl_;
    const std::span<const std::byte> vertex_bytes = std::as_bytes(std::span(mesh.vertices));
    const std::span<const std::byte> index_bytes = std::as_bytes(std::span(mesh.indices));

    auto vertices = rhi::Buffer::create(
        r.device, {.name = std::format("{} vertices", name),
                   .size = vertex_bytes.size(),
                   .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                   .memory = rhi::MemoryUsage::GpuOnly});
    if (!vertices) {
        return std::unexpected(vertices.error());
    }
    auto indices = rhi::Buffer::create(
        r.device, {.name = std::format("{} indices", name),
                   .size = index_bytes.size(),
                   .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                   .memory = rhi::MemoryUsage::GpuOnly});
    if (!indices) {
        return std::unexpected(indices.error());
    }
    if (auto uploaded = r.uploader.upload(*vertices, vertex_bytes); !uploaded) {
        return std::unexpected(uploaded.error());
    }
    if (auto uploaded = r.uploader.upload(*indices, index_bytes); !uploaded) {
        return std::unexpected(uploaded.error());
    }
    return r.meshes.emplace(GpuMesh{.vertices = std::move(*vertices),
                                    .indices = std::move(*indices),
                                    .index_count = static_cast<u32>(mesh.indices.size()),
                                    .radius = bounding_radius(mesh),
                                    .name = std::string(name)});
}

void Renderer::destroy_mesh(MeshHandle mesh) {
    Impl& r = *impl_;
    GpuMesh* gpu = r.meshes.get(mesh);
    if (gpu == nullptr) {
        return;
    }
    // Submitted frames may still draw it; a pending upload into it is recorded (and
    // ordered) before any later frame, so retiring after the next one covers both.
    r.deletions.push(r.timeline->last_submitted() + 1,
                     [old = std::move(*gpu)]() mutable { old = {}; });
    r.meshes.erase(mesh);
}

bool Renderer::has_mesh(MeshHandle mesh) const noexcept {
    return impl_->meshes.contains(mesh);
}

Result<TerrainPatchHandle>
Renderer::create_terrain_patch(std::span<const geometry::TerrainVertex> vertices) {
    return impl_->terrain.create(impl_->device, impl_->uploader, vertices);
}

void Renderer::destroy_terrain_patch(TerrainPatchHandle patch) {
    // As for meshes: a pending upload into it is recorded before any later frame.
    impl_->terrain.destroy(patch, impl_->deletions, impl_->timeline->last_submitted() + 1);
}

Result<MaterialHandle> Renderer::create_material(const MaterialDef& def, std::string_view name) {
    Impl& r = *impl_;
    auto entry = make_material(def, name);
    if (!entry) {
        return std::unexpected(std::move(entry.error()));
    }
    if (r.mesh_pass) {
        if (auto built =
                r.mesh_pass->ensure_pipeline(entry->key, r.swapchain->format(), depth_format);
            !built) {
            PLATO_LOG_ERROR("Material '{}' draws with the default pipeline: {}", name,
                            built.error());
        }
    }
    return r.materials.emplace(std::move(*entry));
}

Result<> Renderer::update_material(MaterialHandle material, const MaterialDef& def) {
    Impl& r = *impl_;
    GpuMaterialEntry* existing = r.materials.get(material);
    if (existing == nullptr) {
        return fail(ErrorCode::NotFound, "no material {}", material);
    }
    auto entry = make_material(def, existing->name);
    if (!entry) {
        return std::unexpected(std::move(entry.error()));
    }
    if (r.mesh_pass) {
        if (auto built =
                r.mesh_pass->ensure_pipeline(entry->key, r.swapchain->format(), depth_format);
            !built) {
            PLATO_LOG_ERROR("Material '{}' draws with the default pipeline: {}", existing->name,
                            built.error());
        }
    }
    // Frames are written from the table when recorded, so in-flight frames keep the
    // values they were recorded with.
    *existing = std::move(*entry);
    return {};
}

void Renderer::destroy_material(MaterialHandle material) {
    if (material != impl_->default_material) {
        impl_->materials.erase(material);
    }
}

bool Renderer::has_material(MaterialHandle material) const noexcept {
    return impl_->materials.contains(material);
}

MaterialHandle Renderer::default_material() const noexcept {
    return impl_->default_material;
}

Result<FrameStatus> Renderer::draw(const FrameView& view) {
    PLATO_PROFILE_ZONE("Renderer::draw");
    Impl& r = *impl_;
    const auto slot = static_cast<u32>(r.frame_counter % r.frames.size());
    FrameSlot& frame = r.frames[slot];
    ++r.frame_counter;

    // 1. Wait until the GPU has finished the last frame that used this slot. With two
    //    slots, that is the frame before last: the GPU keeps working on the previous one.
    //    That frame's GPU timings are now readable.
    {
        PLATO_PROFILE_ZONE("Wait for GPU");
        const Stopwatch wait_timer;
        if (auto waited = r.timeline->wait(frame.submitted); !waited) {
            return std::unexpected(waited.error());
        }
        r.stats.gpu_wait_ms = wait_timer.elapsed_seconds() * 1000.0;
    }
    r.collect_gpu_timings(slot);
    r.collect_capture(frame);
    r.device.set_frame_index(static_cast<u32>(r.frame_counter));

    // 2. Destroy whatever the GPU has finished with.
    auto completed = r.timeline->completed();
    if (!completed) {
        return std::unexpected(completed.error());
    }
    r.deletions.collect(*completed);
    {
        PLATO_PROFILE_ZONE("Shader hot reload");
        r.reload_shaders();
    }

    // 3. A minimized window has no surface to draw to: draw nothing, rebuild nothing.
    const ivec2 pixels = r.window->size_in_pixels();
    if (r.window->minimized() || pixels.x <= 0 || pixels.y <= 0) {
        ++r.stats.frames_skipped;
        return FrameStatus::Skipped;
    }

    // 4. Keep the swapchain matching the window and the vsync setting. This also builds
    //    the first one when the window started minimized. The surface can still have no
    //    area (it lags the window), and then there is nothing to draw to yet.
    const VkExtent2D extent = r.swapchain->extent();
    if (r.swapchain_stale || !r.swapchain->ready() || static_cast<u32>(pixels.x) != extent.width ||
        static_cast<u32>(pixels.y) != extent.height) {
        PLATO_PROFILE_ZONE("Rebuild swapchain");
        if (auto rebuilt = r.rebuild_swapchain(pixels); !rebuilt) {
            return std::unexpected(rebuilt.error());
        }
        if (!r.swapchain->ready()) {
            ++r.stats.frames_skipped;
            return FrameStatus::Skipped;
        }
    }

    // 5. Get an image. Out of date: rebuild next frame, draw nothing now.
    auto acquired = [&] {
        PLATO_PROFILE_ZONE("Acquire image");
        return r.swapchain->acquire(frame.image_acquired);
    }();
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
    r.record(frame, slot, index, view);
    if (auto submitted = r.submit(frame, index); !submitted) {
        return std::unexpected(submitted.error());
    }

    // 7. Present.
    auto presented = [&] {
        PLATO_PROFILE_ZONE("Present");
        return r.swapchain->present(r.device.present_queue().queue, r.render_finished[index],
                                    index);
    }();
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

VkFormat Renderer::color_format() const noexcept {
    return impl_->swapchain->format();
}

RendererStats Renderer::stats() const noexcept {
    RendererStats stats = impl_->stats;
    stats.pending_deletions = impl_->deletions.size();
    // Compile errors are counted by the library; pipeline rejections here.
    stats.failed_shader_reloads += impl_->shaders->failed_reloads();
    stats.meshes = impl_->meshes.size();
    stats.terrain_patches_alive = impl_->terrain.size();
    stats.terrain_bytes = impl_->terrain.bytes();
    stats.materials = impl_->materials.size();
    stats.material_pipelines = impl_->mesh_pass ? impl_->mesh_pass->pipeline_count() : 0;
    stats.uploaded_bytes = impl_->uploader.total_bytes();
    stats.width = impl_->swapchain->extent().width;
    stats.height = impl_->swapchain->extent().height;
    return stats;
}

} // namespace plato::render
