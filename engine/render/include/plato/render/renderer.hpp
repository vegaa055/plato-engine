// Renderer: owns the GPU device and the window's swapchain, and draws frames.
//
// Frame architecture (Phase 1.2):
//
//   - N frames in flight (default 2): the CPU records frame n+1 while the GPU renders
//     frame n. Each frame slot has its own command pool, command buffer and
//     "image acquired" semaphore, reused only after the GPU has finished that slot's
//     previous frame.
//   - One timeline semaphore counts GPU progress: every submission signals the next
//     value, and waiting for a frame slot means waiting for the value it last signalled.
//   - A deletion queue destroys objects once the GPU timeline passes the last frame
//     that could use them (old swapchains today; buffers and images later).
//   - Swapchain rebuilds (resize, vsync change, out-of-date) never stall the GPU: the
//     old swapchain is retired through the deletion queue. A minimized window draws
//     nothing and rebuilds nothing. A window that starts minimized has no swapchain
//     until it first has a size; the colour format is known before.
//
// Per frame: wait for the slot -> collect deletions -> reload changed shaders ->
// rebuild if needed -> acquire -> record -> submit -> present.
//
// Render graph (Phase 7.1, ADR 0040): recording is a list of passes that say which images
// and buffers they use: uploads, the sky's bake, culling, shadows, the scene, bloom, the film,
// debug lines, the overlay, a capture. The barriers between them, and the images made only for
// them, come from that.
//
// Shaders (Phase 1.3): compiled from Slang at build time and loaded through a
// ShaderLibrary, which recompiles them while the program runs when their sources
// change. Pipelines get their layouts from the shaders' reflection. Without compiled
// shaders the renderer falls back to a plain clear.
//
// Geometry (Phase 1.4): create_mesh() uploads vertices and indices through staging
// buffers; the copies are recorded at the start of the next frame, so a mesh can be
// drawn the frame it is created. A frame draws the sky (background.slang, by view
// direction only), then the FrameView's mesh instances (mesh.slang) against a reverse-Z
// depth buffer, all relative to the camera.
//
// GPU-driven (Phase 7.3, ADR 0042): all meshes are pieces of a few large buffers, split into
// meshlets of up to 256 triangles. The CPU lists the instances; compute shaders leave out the
// meshlets that are outside the view, facing away or behind something, and write the draws of
// the rest, for the camera and each shadow cascade. What is hidden is asked of a depth pyramid:
// the last frame's first, then this frame's for what that one hid, so nothing goes missing.
//
// Materials (Phase 3.2): create_material() turns a MaterialDef into a material that
// instances name; update_material() changes it in place (hot reload). Each distinct
// shading model, sidedness and blend gets its own pipeline. Every frame writes its
// lights, materials and instances into one buffer the shaders read through pointers.
//
// Debug drawing (Phase 3.3): a FrameView may carry a DebugDraw; its lines are drawn
// onto the finished picture, against the scene's depth (or over everything), as one-pixel
// lines.
//
// Particles (Phase 6.2): a FrameView's ParticleViews name GPU buffers that a solver keeps
// (plato::particles); they are drawn from there, after the meshes, as added point sprites.
//
// Terrain (Phase 6.3): create_terrain_patch() uploads a patch of a planet, and a
// FrameView's TerrainViews say which are shown and how they join (terrain.hpp). Drawn
// before the meshes; it receives their shadows and casts none.
//
// Space look (Phase 3.5): the FrameView's Lighting and Sky (environment.hpp) set the
// scene's look. Before the scene, the sun's cascaded shadow map is drawn from the
// opaque meshes, and the nebula is baked into a cube map when the sky's settings
// change. The frame then draws the sky (cube map, sun disc), the stars (point sprites,
// regenerated when their settings change), and the meshes, shadowed. request_capture()
// copies a presented frame back to the CPU (screenshots).
//
// High dynamic range (Phase 7.2, ADR 0041): all of that is drawn as light, in 16-bit floats.
// The film pass makes the picture from it (FrameView::film): bloom, exposure (fixed, or
// following what is in the picture), a tone curve, dither. Debug lines are drawn onto the
// picture, so their colours stay what they are. What is lit is lit by the sky too: its cube
// map, blurred by roughness each time it is baked.
//
// Space effects (Phase 7.4, ADR 0043): a FrameView's SpaceView (space.hpp) says where the sun is
// and what is around. What is lit gets the sunlight that comes past planets and moons, through
// air and through rings; air, rings, nebulae and engines' plumes are drawn over the scene, as
// far as its depth goes, before what is transparent.
//
// Debug tooling (Phase 1.5): an optional Overlay (the debug UI) is drawn last, in its
// own colour-only pass. Every pass is a labelled region of the command buffer (seen in
// RenderDoc) and is timed on the GPU with timestamp queries (RendererStats::gpu_zones).
// CPU work is marked with Tracy zones in profiling builds.
//
// The renderer only observes: it reads what it is given and never writes simulation
// state.
//
// High-resolution assets (Phase 7.5, ADR 0044): create_texture() puts a texture in the one
// table that all shaders read; meshes with joints are moved by a compute pass before anything
// looks at them; and each instance is drawn in the coarsest level of detail that looks the same.
//
// Rays and octrees (Phase 7.6, ADR 0045): where the GPU can, and FrameView::rays asks for it, the
// sun's shadows and reflections are found by tracing rays through all that is drawn.
// create_octree() takes voxels, which are drawn (and seen by rays) without making triangles.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/geometry/meshlets.hpp>
#include <plato/render/camera.hpp>
#include <plato/render/debug_draw.hpp>
#include <plato/render/environment.hpp>
#include <plato/render/material.hpp>
#include <plato/render/mesh.hpp>
#include <plato/render/octree.hpp>
#include <plato/render/overlay.hpp>
#include <plato/render/particles.hpp>
#include <plato/render/space.hpp>
#include <plato/render/starfield.hpp>
#include <plato/render/terrain.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/gpu_profiler.hpp>
#include <plato/texture/texture_file.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace plato {

class Window;

namespace render {

struct RendererDesc {
    rhi::DeviceDesc device;
    bool vsync = true;
    /// 1 = CPU and GPU take turns; 2 = they overlap (the usual choice); up to 4.
    u32 frames_in_flight = 2;
    /// Compiled shaders. Empty: "shaders" next to the executable.
    std::filesystem::path shader_directory{};
    /// Recompile shaders when their sources change (development builds).
    bool shader_hot_reload = true;
    /// Texels across each shadow cascade (0: no shadows).
    u32 shadow_map_size = 2048;
    /// Texels across each face of the baked sky.
    u32 sky_size = 512;
};

/// Which meshlets the GPU leaves out (ADR 0042). The picture is the same with any of them:
/// they are choices only for measuring what each saves.
struct Culling {
    bool outside = true;     ///< those outside the view
    bool facing_away = true; ///< those of which only backs would be seen
    bool hidden = true;      ///< those behind something nearer
};

/// What is found by tracing rays (ADR 0045), on GPUs that can (Renderer::traces_rays); on others
/// all of this counts for nothing. Terrain and glows are not in rays' way.
struct Rays {
    /// The sun's shadows: as sharp as they are, however far from the camera, softer the further
    /// what casts them is. Instead of the shadow map's; Shadows::enabled and caster_reach go on
    /// to count.
    bool shadows = false;
    /// What is around in smooth surfaces (shading "pbr"), before the sky.
    bool reflections = false;
    u32 shadow_samples = 4; ///< rays for each pixel, 1-64
    u32 reflection_samples = 4;
    /// Surfaces rougher than this reflect only the sky.
    f32 max_roughness = 0.6F;

    [[nodiscard]] bool any() const noexcept { return shadows || reflections; }
};

/// What to draw this frame. The renderer only reads it.
struct FrameView {
    Camera camera{};
    /// What to draw. Instances of destroyed meshes are skipped.
    std::span<const MeshInstance> meshes{};
    /// Voxels (octree.hpp). The same goes for them.
    std::span<const OctreeInstance> octrees{};
    /// The sun (and its shadows), fill and ambient light.
    Lighting lighting{};
    /// Deep space, the nebula, the stars and the sun's disc.
    Sky sky{};
    /// The view's axes (the camera's, the meshes', the lighting's) in the sky's: the
    /// inertial axes the sky is fixed to. Identity unless the view is in a frame that
    /// is turned or turning, such as a planet's surface: there the sky turns
    /// overhead (sim::Frames gives it). The sun's direction in `lighting` is in the
    /// view's axes; its disc is drawn where that puts it in the sky.
    dquat sky_orientation{1.0, 0.0, 0.0, 0.0};
    /// Stars to draw instead of the ones `sky` would have generated: a catalogue's
    /// (stars_of()). They must stay as they are while `stars_version`, which must not be 0,
    /// stays the same: they are uploaded when it changes.
    std::span<const Star> stars{};
    u64 stars_version = 0;
    /// Planets' terrain, drawn before the meshes.
    std::span<const TerrainView> terrain{};
    /// Particle clouds, drawn from GPU buffers (particles.hpp) after the meshes.
    std::span<const ParticleView> particles{};
    /// The sun as a body, what comes before it, air, rings, nebulae and plumes.
    SpaceView space{};
    /// Lines, arrows and trails to draw over the scene. Null: none.
    const DebugDraw* debug = nullptr;
    Culling culling{};
    Rays rays{};
    /// Meshes are drawn in a coarser level of detail where that is off by no more than this many
    /// pixels, and octrees down to voxels that are this large. 0: always in full.
    f32 detail_pixels = 1.0F;
    /// From light to picture: exposure, tone curve, bloom.
    Film film{};
    /// Since the last frame, for what follows the picture in its own time (the automatic
    /// exposure).
    f32 seconds = 1.0F / 60.0F;
    /// The picture faded to black: 0 not at all, 1 all the way. The overlay is not.
    f32 fade = 0.0F;
    /// Drawn over the scene, last. Null: none.
    Overlay* overlay = nullptr;
};

/// What happened to one frame.
enum class FrameStatus : u8 {
    Presented,
    Skipped, ///< Nothing drawn: minimized window, or the swapchain was out of date.
};

struct RendererStats {
    u64 frames_presented = 0;
    u64 frames_skipped = 0;
    u32 swapchain_rebuilds = 0;
    u32 frames_in_flight = 0;
    usize pending_deletions = 0;
    /// How long the last frame's CPU waited for the GPU to free its frame slot.
    f64 gpu_wait_ms = 0.0;
    /// Shader hot reloads that were applied, and ones rejected (compile error, or a
    /// layout the C++ side does not match). Rejected reloads keep the old shader.
    u32 shader_reloads = 0;
    u32 failed_shader_reloads = 0;
    /// The last presented frame: instances of meshes, the meshlets they have, and commands
    /// that drew them.
    u32 instances = 0;
    u32 meshlets = 0;
    u32 coarser_instances = 0; ///< drawn in less than full detail
    u32 moved_instances = 0;   ///< whose vertices joints moved
    u32 draw_commands = 0;
    u32 pipeline_binds = 0;
    /// What the GPU made of them, in the latest frame it has finished (frames_in_flight
    /// behind): the meshlets drawn, and why the others were not.
    u32 draws = 0;
    u64 triangles = 0;
    u32 outside = 0;
    u32 facing_away = 0;
    u32 hidden = 0;
    u32 octree_instances = 0;
    /// With rays: what is in their way, the acceleration structures built for the last frame
    /// (the scene's own not counted), and those kept for meshes with the GPU memory they take.
    u32 ray_instances = 0;
    u32 ray_builds = 0;
    usize ray_structures = 0;
    u64 ray_bytes = 0;
    u32 shadow_draws = 0; ///< casters' meshlets drawn into the shadow cascades
    u64 shadow_triangles = 0;
    u32 debug_lines = 0;
    u32 particles = 0;
    u32 terrain_patches = 0;
    u64 terrain_triangles = 0;
    u32 shadow_cascades = 0;   ///< cascades drawn (0: no shadows)
    u32 stars = 0;             ///< in the starfield
    u32 sky_bakes = 0;         ///< times the sky's cube map was baked, so far
    f32 exposure_stops = 0.0F; ///< the picture's exposure, the automatic part with it
    /// Meshes alive, the GPU memory set aside for them and how much of it they take, and bytes
    /// uploaded to the GPU so far.
    usize meshes = 0;
    u64 mesh_bytes = 0;
    u64 mesh_bytes_used = 0;
    u64 uploaded_bytes = 0;
    /// Octrees alive, and the GPU memory of their nodes (which is in mesh_bytes_used).
    usize octrees = 0;
    u64 octree_bytes = 0;
    /// Textures alive, and the GPU memory of their pixels.
    usize textures = 0;
    u64 texture_bytes = 0;
    /// The last frame's passes that ran and that nothing needed, and the barriers between
    /// them; the images made for passes only, and the GPU memory they take.
    u32 passes = 0;
    u32 dropped_passes = 0;
    u32 barriers = 0;
    u32 transient_images = 0;
    u64 transient_bytes = 0;
    /// Terrain patches alive, and the GPU memory set aside for them.
    usize terrain_patches_alive = 0;
    u64 terrain_bytes = 0;
    /// Materials alive (the default included), and material pipelines built.
    usize materials = 0;
    usize material_pipelines = 0;
    /// GPU time of the latest frame the GPU has finished (frames_in_flight behind), in
    /// total and per pass. Empty on GPUs that cannot time their graphics queue.
    f64 gpu_frame_ms = 0.0;
    std::vector<rhi::GpuTiming> gpu_zones;
    /// Swapchain size in pixels.
    u32 width = 0;
    u32 height = 0;
};

/// A frame copied back from the GPU: 8-bit sRGB RGBA, rows top to bottom.
struct Capture {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba;
};

class Renderer {
public:
    /// `window` must outlive the renderer and be created with `vulkan = true`.
    [[nodiscard]] static Result<Renderer> create(const Window& window, RendererDesc desc);

    ~Renderer();
    Renderer(Renderer&& other) noexcept;
    Renderer& operator=(Renderer&& other) noexcept;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    /// Draw `view` and present it. Errors are unrecoverable (device lost and the
    /// like); a bad shader edit is not an error, it is logged and the old one kept.
    [[nodiscard]] Result<FrameStatus> draw(const FrameView& view);

    /// Upload `mesh` (copied now; drawn from the next frame on). `name` labels its
    /// buffers in debuggers.
    [[nodiscard]] Result<MeshHandle> create_mesh(const MeshData& mesh, std::string_view name);
    /// The same with its meshlets made already (geometry::build_meshlets, which reorders the
    /// mesh), so that other threads can do that work.
    [[nodiscard]] Result<MeshHandle> create_mesh(const MeshData& mesh,
                                                 std::span<const geometry::Meshlet> meshlets,
                                                 std::string_view name);
    /// The same in several levels of detail (geometry::build_detail, or a cooked mesh's), of
    /// which each instance is drawn in one.
    [[nodiscard]] Result<MeshHandle>
    create_mesh(const MeshData& mesh, const geometry::MeshDetail& detail, std::string_view name);
    /// Free a mesh once the GPU has finished with it. Its handle goes stale at once.
    void destroy_mesh(MeshHandle mesh);
    [[nodiscard]] bool has_mesh(MeshHandle mesh) const noexcept;

    /// Upload an octree of voxels (copied now; drawn from the next frame on).
    [[nodiscard]] Result<OctreeHandle> create_octree(const geometry::Octree& octree,
                                                     std::string_view name);
    /// Free an octree once the GPU has finished with it.
    void destroy_octree(OctreeHandle octree);
    [[nodiscard]] bool has_octree(OctreeHandle octree) const noexcept;

    /// Whether this GPU does what FrameView::rays asks for.
    [[nodiscard]] bool traces_rays() const noexcept;

    /// Upload a terrain patch: geometry::patch_vertices vertices, copied now, drawn from
    /// the next frame on.
    [[nodiscard]] Result<TerrainPatchHandle>
    create_terrain_patch(std::span<const geometry::TerrainVertex> vertices);
    /// Its memory is used again once the GPU has finished with it.
    void destroy_terrain_patch(TerrainPatchHandle patch);

    /// What textures should be read as (texture::read_texture_file).
    [[nodiscard]] texture::TextureSupport texture_support() const noexcept;
    /// Upload a texture (copied now; drawn from the next frame on), for materials to name.
    [[nodiscard]] Result<TextureHandle> create_texture(const texture::TextureData& texture,
                                                       std::string_view name);
    /// Free a texture once the GPU has finished with it. Materials go on without it.
    void destroy_texture(TextureHandle texture);

    /// A material from a definition (validated; its pipeline is built now if it is the
    /// first to need it). `name` is for logs and debuggers. `textures`: those the definition
    /// names; what it names counts for nothing here.
    [[nodiscard]] Result<MaterialHandle> create_material(const MaterialDef& def,
                                                         std::string_view name,
                                                         const MaterialTextures& textures = {});
    /// Change a material in place: instances using it change from the next frame. On
    /// failure (an invalid definition) the material is unchanged.
    [[nodiscard]] Result<> update_material(MaterialHandle material, const MaterialDef& def,
                                           const MaterialTextures& textures = {});
    /// Its instances fall back to the default material. The default cannot be destroyed.
    void destroy_material(MaterialHandle material);
    [[nodiscard]] bool has_material(MaterialHandle material) const noexcept;
    /// White lambert: what instances without a (live) material use.
    [[nodiscard]] MaterialHandle default_material() const noexcept;

    /// Copy the next frame presented (overlay included) back to the CPU. Fails when the
    /// swapchain's images cannot be copied (the surface does not allow it, or their
    /// format is not 8-bit RGBA or BGRA).
    [[nodiscard]] Result<> request_capture();
    /// The requested frame once the GPU has finished it (a frame or two after the
    /// request), once; otherwise empty.
    [[nodiscard]] std::optional<Capture> take_capture();

    /// Switch vsync; the swapchain is rebuilt on the next frame.
    void set_vsync(bool vsync) noexcept;
    [[nodiscard]] bool vsync() const noexcept;

    [[nodiscard]] const rhi::Device& device() const noexcept;
    /// Colour format of the frames drawn (the swapchain's; overlays build pipelines
    /// for it).
    [[nodiscard]] VkFormat color_format() const noexcept;
    [[nodiscard]] RendererStats stats() const noexcept;

private:
    struct Impl;
    explicit Renderer(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace render
} // namespace plato
