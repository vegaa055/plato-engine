#include <plato/core/log.hpp>
#include <plato/core/profile.hpp>
#include <plato/core/time.hpp>
#include <plato/platform/window.hpp>
#include <plato/render/renderer.hpp>
#include <plato/render/shader_library.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/buffer_heap.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/swapchain.hpp>
#include <plato/rhi/texture_table.hpp>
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

#include "cull_pass.hpp"
#include "debug_pass.hpp"
#include "exposure.hpp"
#include "film_pass.hpp"
#include "lit_set.hpp"
#include "media_pass.hpp"
#include "mesh_pass.hpp"
#include "octree_pass.hpp"
#include "particle_pass.hpp"
#include "ray_scene.hpp"
#include "render_graph.hpp"
#include "shadow_cascades.hpp"
#include "shadow_pass.hpp"
#include "sky_pass.hpp"
#include "space_data.hpp"
#include "terrain_pass.hpp"

namespace plato::render {
namespace {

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
    rhi::Buffer space_data;   ///< and what is in space, and its particle clouds
    rhi::Buffer octree_data;  ///< this frame's octrees
    rhi::Buffer ray_data;     ///< what rays need to know of what they meet
    /// A capture's pixels, copied from the swapchain image by this slot's last frame.
    rhi::Buffer capture;
    bool capture_pending = false;
    VkExtent2D capture_extent{};
    bool capture_bgra = false;
    Meter meter;                   ///< the light of this slot's last frame, for the exposure
    CullReadback cull_counts;      ///< what of its meshes was drawn
    rhi::DescriptorPool pass_sets; ///< for the images of this frame's passes
};

/// The images a frame's passes read, with room to spare: bloom's, twice, the film's, and the
/// depth for each planet's air and each nebula.
constexpr u32 max_pass_sets = 64;

/// Meshes' and octrees' data, read by shaders, drawn from, and made into what rays go through.
VkBufferUsageFlags mesh_usage(const rhi::Device& device) noexcept {
    return VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
           device.build_input_usage();
}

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
    /// Swapchains that were replaced, and their semaphores: apart from the rest, as these may
    /// have to go early (rebuild_swapchain).
    rhi::DeletionQueue old_swapchains;
    rhi::StagingUploader uploader;
    std::optional<ShaderLibrary> shaders;
    /// Empty when their shaders are missing: frames are then a plain clear.
    std::optional<SkyPass> sky;
    std::optional<ShadowPass> shadow_pass;
    std::optional<LitSet> lit; ///< the shadow map and the sky's light: what is lit needs it
    std::optional<MeshPass> mesh_pass;
    std::optional<CullPass> cull_pass; ///< if and only if there is a mesh pass
    std::optional<SkinPass> skin_pass;
    std::optional<TerrainPass> terrain_pass;
    std::optional<OctreePass> octree_pass;
    std::optional<RayScene> ray_scene; ///< only if the GPU traces rays
    std::optional<ParticlePass> particle_pass;
    std::optional<DebugPass> debug_pass;
    std::optional<FilmPass> film; ///< without it a frame is a plain clear
    std::optional<MediaPass> media_pass;
    SpaceData space;
    ExposureControl exposure;
    rhi::BufferHeap mesh_heap; ///< the meshes' vertices, meshlets and indices
    MeshStore meshes;
    OctreeStore octrees;
    TerrainStore terrain;
    std::optional<rhi::TextureTable> texture_table;
    TextureStore textures;
    MaterialStore materials;
    MaterialHandle default_material;
    /// Each frame's passes. Its transient images (the depth buffer) are shared by the frames
    /// in flight, which run in order on one queue, and follow the swapchain's size.
    std::optional<RenderGraph> graph;
    rhi::GpuProfiler profiler;
    std::vector<FrameSlot> frames;
    /// One per swapchain image: presentation may hold an image's semaphore after the
    /// frame that signalled it finished, so it is reused only when that image is
    /// acquired again.
    std::vector<VkSemaphore> render_finished;

    bool vsync = true;
    bool swapchain_vsync = true; ///< what the last swapchain was made for
    bool swapchain_stale = false;
    u32 shadow_size = 0; ///< RendererDesc::shadow_map_size: 0 means no shadows
    bool capture_requested = false;
    std::optional<Capture> capture_ready;
    u64 frame_counter = 0;
    RendererStats stats;

    explicit Impl(rhi::Device&& created) noexcept
        : device(std::move(created))
        , uploader(device)
        , space(device)
        , mesh_heap(device, {.name = "Meshes", .usage = mesh_usage(device)}) {}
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
        old_swapchains.flush();
        uploader.clear();
        ray_scene.reset();
        meshes.clear();
        octrees.clear();
        mesh_heap.clear();
        textures.clear();
        texture_table.reset();
        terrain.clear();
        for (FrameSlot& frame : frames) {
            frame.mesh_data = {};
            frame.debug_data = {};
            frame.terrain_data = {};
            frame.space_data = {};
            frame.octree_data = {};
            frame.ray_data = {};
            frame.capture = {};
            frame.meter = {};
            frame.cull_counts = {};
            frame.pass_sets = {};
        }
        graph.reset();
        profiler = {};
        debug_pass.reset();
        film.reset();
        media_pass.reset();
        space.clear();
        particle_pass.reset();
        terrain_pass.reset();
        octree_pass.reset();
        skin_pass.reset();
        cull_pass.reset();
        mesh_pass.reset();
        lit.reset();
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
    [[nodiscard]] Result<void> rebuild_swapchain(ivec2 pixels);
    void reload_shaders();
    [[nodiscard]] Result<void> record(FrameSlot& frame, u32 slot, u32 image_index,
                                      const FrameView& view);
    /// The sky, terrain and octrees.
    void draw_scene(FrameSlot& frame, const PassContext& pass, const FrameView& view,
                    const FrameLight& light);
    /// Puts what is drawn in the way of rays, once all of that is prepared. False if there is
    /// nothing to trace after all.
    [[nodiscard]] bool add_rays(const FrameView& view, bool meshes_drawn, const SkinPass* skins);
    void draw_particles(const PassContext& pass, const FrameView& view);
    void draw_meshes(VkCommandBuffer cmd, std::span<const DrawBatch> batches,
                     const IndirectDraws& written);
    /// A pass that copies the target into the slot's capture buffer. `buffer_state` must last
    /// until the graph has executed.
    void add_capture(FrameSlot& frame, GraphImage target, AccessState& buffer_state);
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

        const VkDescriptorPoolSize sizes[]{
            {.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
             .descriptorCount = 2 * max_pass_sets},
            {.type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = max_pass_sets}};
        auto sets = rhi::DescriptorPool::create(device, std::format("Frame {} pass sets", i),
                                                max_pass_sets, sizes);
        if (!sets) {
            return std::unexpected(sets.error());
        }
        frame.pass_sets = std::move(*sets);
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
    // Swapchains older than the one that is replaced go first when the way of presenting changes,
    // at the price of a wait. NVIDIA's driver (610.88, Windows) refuses otherwise, with
    // VK_ERROR_OUT_OF_DEVICE_MEMORY: in a window that began with mailbox, the first time that it
    // goes back to it from FIFO. While only the size changes, any number may be left.
    if (vsync != swapchain_vsync && !old_swapchains.empty()) {
        device.wait_idle();
        old_swapchains.flush();
    }

    // Anything submitted so far may still use the old swapchain and its semaphores.
    // The extra frames of margin cover presentation, which the timeline does not track.
    const u64 safe_after = timeline->last_submitted() + u64{stats.frames_in_flight};

    const VkDevice vk = device.device();
    old_swapchains.push(safe_after, [vk, semaphores = std::move(render_finished)] {
        for (const VkSemaphore semaphore : semaphores) {
            vkDestroySemaphore(vk, semaphore, nullptr);
        }
    });
    render_finished.clear();

    auto rebuilt = swapchain->recreate(
        {.width = static_cast<u32>(pixels.x), .height = static_cast<u32>(pixels.y), .vsync = vsync},
        old_swapchains, safe_after);
    if (!rebuilt) {
        return rebuilt;
    }
    if (!swapchain->ready()) {
        return {}; // the surface has no area after all; the next frame tries again
    }
    ++stats.swapchain_rebuilds;
    swapchain_vsync = vsync;
    swapchain_stale = false;

    return create_present_semaphores();
}

void Renderer::Impl::reload_shaders() {
    const std::vector<std::string> changed = shaders->poll();
    // Each with the format it is to draw to: only what draws onto the finished picture follows
    // the swapchain's, the rest are rebuilt only when their shader changes.
    std::vector<std::pair<ShaderPipeline*, VkFormat>> pipelines;
    const auto fixed = [&](ShaderPipeline& pipeline) {
        pipelines.emplace_back(&pipeline, pipeline.color_format());
    };
    const auto shown = [&](ShaderPipeline& pipeline) {
        pipelines.emplace_back(&pipeline, swapchain->format());
    };
    if (sky) {
        fixed(sky->bake_pipeline());
        fixed(sky->light_pipeline());
        fixed(sky->background());
        fixed(sky->stars());
    }
    if (shadow_pass) {
        fixed(shadow_pass->pipeline());
    }
    if (mesh_pass) {
        for (ShaderPipeline* pipeline : mesh_pass->pipelines()) {
            fixed(*pipeline);
        }
    }
    if (terrain_pass) {
        for (ShaderPipeline* pipeline : terrain_pass->pipelines()) {
            fixed(*pipeline);
        }
    }
    if (octree_pass) {
        for (ShaderPipeline* pipeline : octree_pass->pipelines()) {
            fixed(*pipeline);
        }
    }
    if (particle_pass) {
        fixed(particle_pass->pipeline());
    }
    if (media_pass) {
        for (ShaderPipeline* pipeline : media_pass->pipelines()) {
            fixed(*pipeline);
        }
    }
    if (film) {
        fixed(film->down());
        fixed(film->up());
        shown(film->film());
    }
    if (debug_pass) {
        shown(debug_pass->tested());
        shown(debug_pass->overlay());
    }
    std::vector<ComputeShader*> compute;
    if (cull_pass) {
        std::ranges::copy(cull_pass->shaders(), std::back_inserter(compute));
    }
    if (skin_pass) {
        std::ranges::copy(skin_pass->shaders(), std::back_inserter(compute));
    }
    if (media_pass) {
        std::ranges::copy(media_pass->shaders(), std::back_inserter(compute));
    }
    for (ComputeShader* shader : compute) {
        if (!std::ranges::contains(changed, shader->shader_name())) {
            continue;
        }
        if (auto rebuilt = shader->rebuild(deletions, timeline->last_submitted()); !rebuilt) {
            ++stats.failed_shader_reloads;
            PLATO_LOG_ERROR("Pipeline for '{}' not rebuilt; keeping the previous one: {}",
                            shader->shader_name(), rebuilt.error());
        } else {
            ++stats.shader_reloads;
        }
    }
    for (const auto& [pipeline, format] : pipelines) {
        const bool shader_changed = std::ranges::contains(changed, pipeline->shader_name());
        if (!shader_changed && pipeline->color_format() == format) {
            continue;
        }
        // Frames already submitted may still be using the old pipeline.
        if (auto rebuilt = pipeline->rebuild(format, pipeline->depth_format(), deletions,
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

Result<void> Renderer::Impl::record(FrameSlot& frame, u32 slot, u32 image_index,
                                    const FrameView& view) {
    PLATO_PROFILE_ZONE("Renderer::record");
    const VkCommandBuffer cmd = frame.command_buffer;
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
    // So do the tables of new atmospheres and rings.
    if (auto ready = space.prepare(view, extent, uploader, deletions, timeline->last_submitted(),
                                   frame.space_data);
        !ready) {
        PLATO_LOG_ERROR("Nothing in space: {}", ready.error());
    }
    if (media_pass) {
        media_pass->begin_frame(deletions, timeline->last_submitted());
    }

    graph->begin();
    // What was in the swapchain's image is of no use. The wait on the acquire semaphore
    // happens at COLOR_ATTACHMENT_OUTPUT (submit), so whatever comes first is ordered after
    // that.
    AccessState target_state{.write_stages = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT};
    const GraphImage target = graph->import_image({.name = "Swapchain",
                                                   .image = swapchain->images()[image_index],
                                                   .view = swapchain->image_views()[image_index],
                                                   .extent = extent},
                                                  target_state);
    const GraphImage light =
        graph->create_image({.name = "Light", .extent = extent, .format = light_format});
    const GraphImage depth = graph->create_image({.name = "Depth",
                                                  .extent = extent,
                                                  .format = depth_format,
                                                  .aspect = VK_IMAGE_ASPECT_DEPTH_BIT});

    // New meshes' data first, so this frame can draw them. The staging buffers are
    // freed once this submission (the next timeline value) completes. The uploader makes
    // everything after it wait for its copies: the graph need not know where they go.
    if (!uploader.empty()) {
        graph->add_pass("Uploads").keep().record([this](const PassContext& pass) {
            uploader.record(pass.cmd, deletions, timeline->last_submitted() + 1);
        });
    }
    std::optional<SkyPass::Maps> sky_maps;
    if (sky) {
        sky_maps = sky->add_to(*graph, view.sky);
        stats.sky_bakes = sky->bakes();
    }

    // The frame's mesh data, then the sun's shadow map from it.
    const f32 aspect = static_cast<f32>(extent.width) / static_cast<f32>(extent.height);
    const u32 map_size = shadow_pass ? shadow_pass->map_size() : 0;
    const u64 in_use_until = timeline->last_submitted();
    // Rays need not be prepared for if there is nothing for them to meet.
    VkDeviceAddress rays = 0;
    if (ray_scene && mesh_pass && view.rays.any() &&
        !(view.meshes.empty() && view.octrees.empty())) {
        if (const auto begun =
                ray_scene->begin(view, extent, frame.ray_data, deletions, in_use_until)) {
            rays = *begun;
        } else {
            PLATO_LOG_ERROR("No rays: {}", begun.error());
        }
    } else if (ray_scene && !view.rays.any() && ray_scene->bytes() > 0) {
        ray_scene->release(deletions, in_use_until);
    }
    const bool cascaded = shadow_size > 0 && !(rays != 0 && view.rays.shadows);
    const CascadeSet cascades =
        cascaded ? fit_cascades(view.camera, aspect, view.lighting, map_size) : CascadeSet{};
    const FrameLight light_of_frame{.cascades = cascades,
                                    .shadow_map_size = cascades.count > 0 ? map_size : 0,
                                    .space = space.space(),
                                    .rays = rays};
    std::optional<GraphImage> shadow_map;
    stats.shadow_cascades = cascades.count;
    bool traced = false; // there is something for rays to go through
    bool culled = false; // there are meshes, and the GPU chooses which of them are drawn
    if (mesh_pass) {
        SkinPass* skins = skin_pass ? &*skin_pass : nullptr;
        if (skins != nullptr) {
            skins->begin(deletions, in_use_until);
        }
        const MeshAssets assets{.meshes = meshes,
                                .materials = materials,
                                .textures = textures,
                                .default_material = default_material,
                                .skins = skins};
        auto ready =
            cull_pass->begin(view, extent, cascades, deletions, in_use_until)
                .and_then([&](const CullViews& views) {
                    return mesh_pass->prepare(extent, view, assets, light_of_frame, views,
                                              frame.mesh_data);
                })
                .and_then([&]() -> Result<> {
                    if (mesh_pass->meshlets() == 0) {
                        return {};
                    }
                    culled = true;
                    if (skins != nullptr) {
                        skins->add_to(*graph);
                    }
                    return cull_pass->add_first(*graph, mesh_pass->to_cull(), cascades.count,
                                                deletions, in_use_until, skins);
                });
        if (!ready) {
            culled = false;
            PLATO_LOG_ERROR("Meshes not drawn: {}", ready.error());
        }
        if (octree_pass) {
            if (auto done = octree_pass->prepare(extent, view, octrees, assets,
                                                 make_frame(view, extent, light_of_frame),
                                                 frame.octree_data);
                !done) {
                PLATO_LOG_ERROR("Octrees not drawn: {}", done.error());
            }
        }
        traced = rays != 0 && add_rays(view, culled, skins);
        shadow_map =
            shadow_pass->add_to(*graph, cascades, *mesh_pass, culled ? &*cull_pass : nullptr,
                                mesh_heap, skins, octree_pass ? &*octree_pass : nullptr);
    }
    stats.octree_instances = octree_pass ? static_cast<u32>(octree_pass->instances().size()) : 0;
    stats.ray_instances = traced ? ray_scene->instances() : 0;
    stats.ray_builds = traced ? ray_scene->builds() : 0;
    stats.instances = culled ? mesh_pass->instances() : 0;
    stats.meshlets = culled ? mesh_pass->meshlets() : 0;
    stats.coarser_instances = culled ? mesh_pass->coarser() : 0;
    stats.moved_instances = culled && skin_pass ? static_cast<u32>(skin_pass->jobs()) : 0;
    stats.draw_commands = 0;
    stats.pipeline_binds = 0;
    stats.particles = 0;

    // The scene, in two passes if meshes may be hidden: what is nearest first, as far as the
    // last frame tells, and then what turns out not to be behind that. What is transparent
    // comes last: after the air, rings and so on between things, if there are any.
    const bool twice = culled && cull_pass->twice();
    const bool media = media_pass && (!space.air().empty() || space.plume_count() > 0 ||
                                      !view.space.nebulae.empty());
    const auto transparent = [&, culled](const PassContext& pass) {
        if (culled && !mesh_pass->blended().empty()) {
            const rhi::GpuScope scope = pass.part("Meshes");
            draw_meshes(pass.cmd, mesh_pass->blended(), cull_pass->blended());
        }
        draw_particles(pass, view);
    };
    const auto reads = [&](RenderPass& pass) {
        pass.untimed(); // its parts are
        if (sky_maps) {
            pass.uses(sky_maps->sky, Use::FragmentSampled);
            pass.uses(sky_maps->light, Use::FragmentSampled);
        }
        if (shadow_map) {
            pass.uses(*shadow_map, Use::FragmentSampled);
        }
        if (traced) {
            ray_scene->read_by(pass);
        }
        if (culled) {
            pass.uses(cull_pass->draws(), Use::IndirectRead);
            if (skin_pass) {
                skin_pass->read_by(pass, Use::VertexRead);
            }
        }
    };
    RenderPass& scene = graph->add_pass("Scene")
                            .color(light, vec4(view.sky.background_color, 1.0F))
                            .depth(depth, 0.0F); // reverse-Z: far
    reads(scene);
    scene.record([&, culled, last = !twice && !media](const PassContext& pass) {
        draw_scene(frame, pass, view, light_of_frame);
        if (culled) {
            const rhi::GpuScope scope = pass.part("Meshes");
            draw_meshes(pass.cmd, mesh_pass->opaque(), cull_pass->first());
        }
        if (last) {
            transparent(pass);
        }
    });
    if (twice) {
        cull_pass->add_again(*graph, depth);
        RenderPass& rest = graph->add_pass("Scene, rest").color(light).depth(depth);
        reads(rest);
        rest.record([&, last = !media](const PassContext& pass) {
            {
                const rhi::GpuScope scope = pass.part("Meshes");
                draw_meshes(pass.cmd, mesh_pass->opaque(), cull_pass->again());
            }
            if (last) {
                transparent(pass);
            }
        });
    }
    if (media) {
        media_pass->add_to(*graph, light, depth, view, extent, space);
        if ((culled && !mesh_pass->blended().empty()) || !view.particles.empty()) {
            RenderPass& after = graph->add_pass("Scene, transparent").color(light).depth(depth);
            reads(after);
            after.record(transparent);
        }
    }
    if (culled) {
        cull_pass->add_readback(*graph, frame.cull_counts);
    }

    // The light becomes a picture. Lines go onto that, so that their colours are what was
    // asked for, tested against the scene's depth.
    if (view.fade >= 1.0F) {
        exposure.cut(); // what comes after the dark may be another scene
    }
    stats.exposure_stops = exposure.update(view.film.exposure, frame.meter.read(), view.seconds);
    stats.debug_lines = 0;
    if (film) {
        film->add_to(*graph, light, target, extent,
                     {.film = view.film, .stops = stats.exposure_stops, .fade = view.fade},
                     frame.meter);
        if (debug_pass && view.debug != nullptr && view.debug->line_count() > 0) {
            graph->add_pass("Debug lines")
                .color(target)
                .depth(depth)
                .record([&](const PassContext& pass) {
                    if (auto lines =
                            debug_pass->record(pass.cmd, pass.extent, view, frame.debug_data)) {
                        stats.debug_lines = *lines;
                    } else {
                        PLATO_LOG_ERROR("Debug lines not drawn: {}", lines.error());
                    }
                });
        }
    } else {
        graph->add_pass("Clear").color(target, vec4(view.sky.background_color, 1.0F));
    }
    // The overlay draws over the finished picture in a pass of its own, colour only.
    if (view.overlay != nullptr) {
        graph->add_pass("Overlay").color(target).record([&](const PassContext& pass) {
            view.overlay->record(
                {.cmd = pass.cmd, .extent = pass.extent, .format = swapchain->format()});
        });
    }
    AccessState capture_state;
    if (capture_requested) {
        add_capture(frame, target, capture_state);
    }
    graph->finish(target, Use::Presented);

    frame.pass_sets.reset(); // the GPU is done with this slot's last frame
    if (auto done =
            graph->execute(cmd, &profiler, deletions, timeline->last_submitted(), &frame.pass_sets);
        !done) {
        return done;
    }
    const GraphStats& passes = graph->stats();
    stats.passes = passes.passes;
    stats.dropped_passes = passes.dropped;
    stats.barriers = passes.barriers;
    stats.transient_images = passes.transient_images;
    stats.transient_bytes = passes.transient_bytes;

    profiler.end_frame(cmd);
    PLATO_VK_VERIFY(vkEndCommandBuffer(cmd));
    return {};
}

bool Renderer::Impl::add_rays(const FrameView& view, bool meshes_drawn, const SkinPass* skins) {
    Result<> added{};
    if (meshes_drawn) {
        added = ray_scene->add(view, *mesh_pass, meshes);
    }
    if (added && octree_pass) {
        added = ray_scene->add(*octree_pass);
    }
    if (added) {
        added = ray_scene->add_to(*graph, skins);
    }
    if (!added) {
        PLATO_LOG_ERROR("No rays: {}", added.error());
        // What was to be built has not been: next time it all is, anew.
        ray_scene->release(deletions, timeline->last_submitted());
    }
    return added.has_value();
}

void Renderer::Impl::draw_scene(FrameSlot& frame, const PassContext& pass, const FrameView& view,
                                const FrameLight& light) {
    const VkCommandBuffer cmd = pass.cmd;
    const VkExtent2D extent = pass.extent;
    if (sky) {
        const rhi::GpuScope scope = pass.part("Sky");
        sky->record_background(cmd, extent, view);
        sky->record_stars(cmd, extent, view);
    }
    stats.terrain_patches = 0;
    stats.terrain_triangles = 0;
    if (terrain_pass && !view.terrain.empty()) {
        const rhi::GpuScope scope = pass.part("Terrain");
        if (auto patches = terrain_pass->record(cmd, extent, view, terrain, light, lit->handle(),
                                                space, frame.terrain_data)) {
            stats.terrain_patches = patches->patches;
            stats.terrain_triangles = patches->triangles;
        } else {
            PLATO_LOG_ERROR("Terrain not drawn: {}", patches.error());
        }
    }
    if (octree_pass && !octree_pass->instances().empty()) {
        const rhi::GpuScope scope = pass.part("Octrees");
        octree_pass->record(cmd, {.lit = lit->handle(), .textures = texture_table->set()});
    }
}

void Renderer::Impl::draw_meshes(VkCommandBuffer cmd, std::span<const DrawBatch> batches,
                                 const IndirectDraws& written) {
    stats.pipeline_binds += mesh_pass->record(
        cmd, batches, written, mesh_heap, {.lit = lit->handle(), .textures = texture_table->set()});
    stats.draw_commands += static_cast<u32>(batches.size());
}

void Renderer::Impl::draw_particles(const PassContext& pass, const FrameView& view) {
    if (particle_pass && !view.particles.empty() && space.particles() != 0) {
        const rhi::GpuScope scope = pass.part("Particles");
        stats.particles = particle_pass->record(pass.cmd, view, space.particles());
    }
}

void Renderer::Impl::add_capture(FrameSlot& frame, GraphImage target, AccessState& buffer_state) {
    capture_requested = false;
    const VkExtent2D extent = swapchain->extent();
    const u64 size = u64{extent.width} * extent.height * 4;
    if (frame.capture.size() < size) {
        auto buffer = rhi::Buffer::create(device, {.name = "Capture",
                                                   .size = size,
                                                   .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                   .memory = rhi::MemoryUsage::Readback});
        if (!buffer) {
            PLATO_LOG_ERROR("No capture: {}", buffer.error());
            return;
        }
        frame.capture = std::move(*buffer); // the slot's GPU work is done: safe to replace
    }
    const GraphBuffer pixels = graph->import_buffer("Capture", buffer_state);
    graph->add_pass("Capture")
        .uses(target, Use::CopySource)
        .uses(pixels, Use::CopyTarget, Before::Discard)
        .record([&frame, target, extent](const PassContext& pass) {
            const VkBufferImageCopy region{
                .bufferOffset = 0,
                .bufferRowLength = 0, // tightly packed
                .bufferImageHeight = 0,
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                     .mipLevel = 0,
                                     .baseArrayLayer = 0,
                                     .layerCount = 1},
                .imageOffset = {0, 0, 0},
                .imageExtent = {extent.width, extent.height, 1}};
            vkCmdCopyImageToBuffer(pass.cmd, pass.graph->image(target),
                                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, frame.capture.handle(), 1,
                                   &region);
        });
    // The host sees it when the submission's timeline value is reached, which
    // collect_capture waits for.
    graph->finish(pixels, Use::HostRead);

    frame.capture_pending = true;
    frame.capture_extent = extent;
    frame.capture_bgra = capture_bgra(swapchain->format()).value_or(true);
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
    impl->swapchain_vsync = desc.vsync;

    if (auto created = impl->create_frame_slots(desc.frames_in_flight); !created) {
        return std::unexpected(created.error());
    }
    // A window that starts minimized has no swapchain yet: the first frame drawn after
    // it gets a size builds the swapchain and its semaphores, as after any minimize.
    if (impl->swapchain->ready()) {
        if (auto created = impl->create_present_semaphores(); !created) {
            return std::unexpected(created.error());
        }
    } else {
        PLATO_LOG_INFO("The window has no area; the swapchain waits until it has one");
    }
    auto profiler = rhi::GpuProfiler::create(impl->device, desc.frames_in_flight, 48);
    if (!profiler) {
        return std::unexpected(profiler.error());
    }
    impl->profiler = std::move(*profiler);
    impl->graph.emplace(impl->device);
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
    if (auto film = FilmPass::create(impl->device, *impl->shaders, impl->swapchain->format())) {
        impl->film.emplace(std::move(*film));
    } else {
        PLATO_LOG_WARN("No film pipelines ({}); frames will be a plain clear", film.error());
    }
    if (auto sky = SkyPass::create(impl->device, *impl->shaders, light_format, depth_format,
                                   std::max(desc.sky_size, 1U))) {
        impl->sky.emplace(std::move(*sky));
    } else {
        PLATO_LOG_WARN("No sky ({}); nor anything lit", sky.error());
    }
    impl->shadow_size = desc.shadow_map_size;
    if (auto shadow_pass = ShadowPass::create(impl->device, *impl->shaders, desc.shadow_map_size)) {
        impl->shadow_pass.emplace(std::move(*shadow_pass));
    } else {
        PLATO_LOG_WARN("No shadow pipeline ({}); nor anything lit", shadow_pass.error());
    }
    if (impl->sky && impl->shadow_pass) {
        if (auto lit = LitSet::create(impl->device, impl->shadow_pass->map(), impl->sky->light())) {
            impl->lit.emplace(std::move(*lit));
        } else {
            return std::unexpected(lit.error());
        }
    }
    auto table = rhi::TextureTable::create(impl->device);
    if (!table) {
        return std::unexpected(table.error());
    }
    impl->texture_table.emplace(std::move(*table));
    if (auto skin_pass = SkinPass::create(impl->device, *impl->shaders)) {
        impl->skin_pass.emplace(std::move(*skin_pass));
    } else {
        PLATO_LOG_WARN("No skinning ({}); meshes with joints will not move", skin_pass.error());
    }
    if (impl->lit) {
        if (auto mesh_pass =
                MeshPass::create(impl->device, *impl->shaders, light_format, depth_format)) {
            auto cull_pass = CullPass::create(impl->device, *impl->shaders);
            if (cull_pass) {
                impl->mesh_pass.emplace(std::move(*mesh_pass));
                impl->cull_pass.emplace(std::move(*cull_pass));
            } else {
                PLATO_LOG_WARN("No culling ({}); meshes will not be drawn", cull_pass.error());
            }
        } else {
            PLATO_LOG_WARN("No mesh pipelines ({}); meshes will not be drawn", mesh_pass.error());
        }
        if (auto terrain_pass = TerrainPass::create(impl->device, *impl->shaders, impl->uploader,
                                                    light_format, depth_format)) {
            impl->terrain_pass.emplace(std::move(*terrain_pass));
        } else {
            PLATO_LOG_WARN("No terrain pipeline ({}); terrain will not be drawn",
                           terrain_pass.error());
        }
    }
    if (impl->mesh_pass) {
        if (auto octree_pass = OctreePass::create(impl->device, *impl->shaders, light_format,
                                                  depth_format, ShadowPass::format)) {
            impl->octree_pass.emplace(std::move(*octree_pass));
        } else {
            PLATO_LOG_WARN("No octree pipelines ({}); octrees will not be drawn",
                           octree_pass.error());
        }
        if (impl->device.ray_query()) {
            impl->ray_scene.emplace(impl->device);
        }
    }
    if (auto particle_pass =
            ParticlePass::create(impl->device, *impl->shaders, light_format, depth_format)) {
        impl->particle_pass.emplace(std::move(*particle_pass));
    } else {
        PLATO_LOG_WARN("No particle pipeline ({}); particles will not be drawn",
                       particle_pass.error());
    }
    if (auto media_pass = MediaPass::create(impl->device, *impl->shaders, light_format)) {
        impl->media_pass.emplace(std::move(*media_pass));
    } else {
        PLATO_LOG_WARN("No pipelines for air, rings, nebulae and plumes ({})", media_pass.error());
    }
    if (auto debug_pass = DebugPass::create(impl->device, *impl->shaders, impl->swapchain->format(),
                                            depth_format)) {
        impl->debug_pass.emplace(std::move(*debug_pass));
    } else {
        PLATO_LOG_WARN("No debug line pipeline ({}); debug drawing is off", debug_pass.error());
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
    MeshData ordered = mesh;
    const std::vector<geometry::Meshlet> meshlets = geometry::build_meshlets(ordered);
    return create_mesh(ordered, meshlets, name);
}

Result<MeshHandle> Renderer::create_mesh(const MeshData& mesh,
                                         std::span<const geometry::Meshlet> meshlets,
                                         std::string_view name) {
    return create_mesh(
        mesh, geometry::MeshDetail{.meshlets = {meshlets.begin(), meshlets.end()}, .levels = {}},
        name);
}

Result<MeshHandle> Renderer::create_mesh(const MeshData& mesh, const geometry::MeshDetail& detail,
                                         std::string_view name) {
    const std::vector<geometry::Meshlet>& meshlets = detail.meshlets;
    if (!mesh.skin.empty() && (mesh.skin.size() != mesh.vertices.size() ||
                               mesh.vertices.size() > SkinPass::most_vertices)) {
        return fail(ErrorCode::InvalidArgument,
                    "mesh '{}' has {} vertices, of which {} follow joints: all or none do, and at "
                    "most {}",
                    name, mesh.vertices.size(), mesh.skin.size(), SkinPass::most_vertices);
    }
    if (meshlets.empty()) {
        return fail(ErrorCode::InvalidArgument,
                    "mesh '{}' needs vertices, and a multiple of 3 indices of them (has {} and {})",
                    name, mesh.vertices.size(), mesh.indices.size());
    }
    Impl& r = *impl_;
    const auto range =
        r.mesh_heap.allocate(packed_size(mesh, meshlets.size()), PackedMesh::alignment);
    if (!range) {
        return fail(range.error().code, "mesh '{}': {}", name, range.error().message);
    }
    const PackedMesh packed = pack_mesh(mesh, meshlets, range->offset);
    if (auto uploaded =
            r.uploader.upload(r.mesh_heap.page(range->page), packed.bytes, range->offset);
        !uploaded) {
        r.mesh_heap.free(*range);
        return std::unexpected(uploaded.error());
    }
    return r.meshes.emplace(describe_mesh(mesh, detail, *range, packed, name));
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
                     [heap = &r.mesh_heap, range = gpu->range] { heap->free(range); });
    if (r.ray_scene) {
        r.ray_scene->forget(mesh, r.deletions, r.timeline->last_submitted() + 1);
    }
    r.meshes.erase(mesh);
}

bool Renderer::has_mesh(MeshHandle mesh) const noexcept {
    return impl_->meshes.contains(mesh);
}

Result<OctreeHandle> Renderer::create_octree(const geometry::Octree& octree,
                                             std::string_view name) {
    if (octree.nodes.empty() || octree.levels > geometry::Octree::most_levels) {
        return fail(ErrorCode::InvalidArgument,
                    "octree '{}' has {} nodes and {} levels: it needs at least one, and at most {}",
                    name, octree.nodes.size(), octree.levels, geometry::Octree::most_levels);
    }
    Impl& r = *impl_;
    const auto bytes = std::as_bytes(std::span(octree.nodes));
    const auto range = r.mesh_heap.allocate(bytes.size(), PackedMesh::alignment);
    if (!range) {
        return fail(range.error().code, "octree '{}': {}", name, range.error().message);
    }
    if (auto uploaded = r.uploader.upload(r.mesh_heap.page(range->page), bytes, range->offset);
        !uploaded) {
        r.mesh_heap.free(*range);
        return std::unexpected(uploaded.error());
    }
    r.stats.octree_bytes += range->size;
    return r.octrees.emplace(
        GpuOctree{.range = *range, .levels = octree.levels, .name = std::string(name)});
}

void Renderer::destroy_octree(OctreeHandle octree) {
    Impl& r = *impl_;
    const GpuOctree* gpu = r.octrees.get(octree);
    if (gpu == nullptr) {
        return;
    }
    r.stats.octree_bytes -= gpu->range.size;
    // As for meshes: a pending upload into it is recorded before any later frame.
    r.deletions.push(r.timeline->last_submitted() + 1,
                     [heap = &r.mesh_heap, range = gpu->range] { heap->free(range); });
    r.octrees.erase(octree);
}

bool Renderer::has_octree(OctreeHandle octree) const noexcept {
    return impl_->octrees.contains(octree);
}

bool Renderer::traces_rays() const noexcept {
    return impl_->ray_scene.has_value();
}

Result<TerrainPatchHandle>
Renderer::create_terrain_patch(std::span<const geometry::TerrainVertex> vertices) {
    return impl_->terrain.create(impl_->device, impl_->uploader, vertices);
}

void Renderer::destroy_terrain_patch(TerrainPatchHandle patch) {
    // As for meshes: a pending upload into it is recorded before any later frame.
    impl_->terrain.destroy(patch, impl_->deletions, impl_->timeline->last_submitted() + 1);
}

texture::TextureSupport Renderer::texture_support() const noexcept {
    return {.block_compression = impl_->device.block_compression()};
}

Result<TextureHandle> Renderer::create_texture(const texture::TextureData& texture,
                                               std::string_view name) {
    Impl& r = *impl_;
    if (texture.levels.empty()) {
        return fail(ErrorCode::InvalidArgument, "texture '{}' has no pixels", name);
    }
    const bool srgb = texture.srgb();
    VkFormat format = VK_FORMAT_UNDEFINED;
    switch (texture.format) {
    case texture::Format::Rgba8:
        format = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
        break;
    case texture::Format::Bc5: format = VK_FORMAT_BC5_UNORM_BLOCK; break;
    case texture::Format::Bc7:
        format = srgb ? VK_FORMAT_BC7_SRGB_BLOCK : VK_FORMAT_BC7_UNORM_BLOCK;
        break;
    }
    if (texture.format != texture::Format::Rgba8 && !r.device.block_compression()) {
        return fail(ErrorCode::Unsupported, "texture '{}': this GPU cannot read its format", name);
    }
    auto image = rhi::Image::create(
        r.device, {.name = name,
                   .extent = {.width = texture.width, .height = texture.height},
                   .format = format,
                   .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                   .mips = static_cast<u32>(texture.levels.size())});
    if (!image) {
        return fail(image.error().code, "texture '{}': {}", name, image.error().message);
    }
    std::vector<rhi::StagingUploader::ImagePart> parts;
    for (u32 l = 0; l < texture.levels.size(); ++l) {
        const texture::Level& level = texture.levels[l];
        parts.push_back({.mip = l,
                         .extent = {.width = level.width, .height = level.height},
                         .offset = level.offset});
    }
    const auto number = r.texture_table->add(image->view());
    if (!number) {
        return fail(number.error().code, "texture '{}': {}", name, number.error().message);
    }
    if (auto uploaded = r.uploader.upload(*image, texture.bytes, parts); !uploaded) {
        r.texture_table->free(*number); // nothing was drawn with it
        return std::unexpected(uploaded.error());
    }
    r.stats.texture_bytes += texture.bytes.size();
    return r.textures.emplace(GpuTexture{.image = std::move(*image),
                                         .number = *number,
                                         .bytes = texture.bytes.size(),
                                         .name = std::string(name)});
}

void Renderer::destroy_texture(TextureHandle texture) {
    Impl& r = *impl_;
    GpuTexture* gpu = r.textures.get(texture);
    if (gpu == nullptr) {
        return;
    }
    r.stats.texture_bytes -= gpu->bytes;
    // As for meshes: a pending upload into it is recorded before any later frame.
    r.deletions.push(
        r.timeline->last_submitted() + 1,
        [table = &*r.texture_table, number = gpu->number, image = std::move(gpu->image)]() mutable {
            image = {};
            table->free(number);
        });
    r.textures.erase(texture);
}

Result<MaterialHandle> Renderer::create_material(const MaterialDef& def, std::string_view name,
                                                 const MaterialTextures& textures) {
    Impl& r = *impl_;
    auto entry = make_material(def, name, textures);
    if (!entry) {
        return std::unexpected(std::move(entry.error()));
    }
    if (r.mesh_pass) {
        if (auto built = r.mesh_pass->ensure_pipeline(entry->key, light_format, depth_format);
            !built) {
            PLATO_LOG_ERROR("Material '{}' draws with the default pipeline: {}", name,
                            built.error());
        }
    }
    return r.materials.emplace(std::move(*entry));
}

Result<> Renderer::update_material(MaterialHandle material, const MaterialDef& def,
                                   const MaterialTextures& textures) {
    Impl& r = *impl_;
    GpuMaterialEntry* existing = r.materials.get(material);
    if (existing == nullptr) {
        return fail(ErrorCode::NotFound, "no material {}", material);
    }
    auto entry = make_material(def, existing->name, textures);
    if (!entry) {
        return std::unexpected(std::move(entry.error()));
    }
    if (r.mesh_pass) {
        if (auto built = r.mesh_pass->ensure_pipeline(entry->key, light_format, depth_format);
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
    if (r.cull_pass) {
        r.cull_pass->read(frame.cull_counts, r.stats);
    }
    r.device.set_frame_index(static_cast<u32>(r.frame_counter));

    // 2. Destroy whatever the GPU has finished with.
    auto completed = r.timeline->completed();
    if (!completed) {
        return std::unexpected(completed.error());
    }
    r.deletions.collect(*completed);
    r.old_swapchains.collect(*completed);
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
    if (auto recorded = r.record(frame, slot, index, view); !recorded) {
        return std::unexpected(recorded.error());
    }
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
    stats.pending_deletions = impl_->deletions.size() + impl_->old_swapchains.size();
    // Compile errors are counted by the library; pipeline rejections here.
    stats.failed_shader_reloads += impl_->shaders->failed_reloads();
    stats.meshes = impl_->meshes.size();
    stats.mesh_bytes = impl_->mesh_heap.bytes();
    stats.mesh_bytes_used = impl_->mesh_heap.used_bytes();
    stats.octrees = impl_->octrees.size();
    if (impl_->ray_scene) {
        stats.ray_structures = impl_->ray_scene->structures();
        stats.ray_bytes = impl_->ray_scene->bytes();
    }
    stats.terrain_patches_alive = impl_->terrain.size();
    stats.terrain_bytes = impl_->terrain.bytes();
    stats.materials = impl_->materials.size();
    stats.textures = impl_->textures.size();
    stats.material_pipelines = impl_->mesh_pass ? impl_->mesh_pass->pipeline_count() : 0;
    stats.uploaded_bytes = impl_->uploader.total_bytes();
    stats.width = impl_->swapchain->extent().width;
    stats.height = impl_->swapchain->extent().height;
    return stats;
}

} // namespace plato::render
