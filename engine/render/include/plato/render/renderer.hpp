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
//     (nor depth buffer) until it first has a size; the colour format is known before.
//
// Per frame: wait for the slot -> collect deletions -> reload changed shaders ->
// rebuild if needed -> acquire -> record (barrier, dynamic rendering, barrier) ->
// submit -> present.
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
// Materials (Phase 3.2): create_material() turns a MaterialDef into a material that
// instances name; update_material() changes it in place (hot reload). Each distinct
// shading model, sidedness and blend gets its own pipeline. Every frame writes its
// lights, materials and instances into one buffer the shaders read through pointers.
//
// Debug drawing (Phase 3.3): a FrameView may carry a DebugDraw; its lines are drawn
// after the meshes, against their depth (or over everything), as one-pixel lines.
//
// Debug tooling (Phase 1.5): an optional Overlay (the debug UI) is drawn last, in its
// own colour-only pass. Every pass is a labelled region of the command buffer (seen in
// RenderDoc) and is timed on the GPU with timestamp queries (RendererStats::gpu_zones).
// CPU work is marked with Tracy zones in profiling builds.
//
// The renderer only observes: it reads what it is given and never writes simulation
// state.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/render/camera.hpp>
#include <plato/render/debug_draw.hpp>
#include <plato/render/material.hpp>
#include <plato/render/mesh.hpp>
#include <plato/render/overlay.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/gpu_profiler.hpp>

#include <filesystem>
#include <memory>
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
};

/// The scene's light: a distant sun, a fill from the opposite side, and ambient light.
/// Colours are linear RGB: what a white lambert surface facing the light shows. The
/// defaults are the look meshes had before materials.
struct Lighting {
    vec3 sun_direction{0.45F, 0.75F, 0.5F}; ///< towards the sun, world space (any length)
    vec3 sun_color{0.94F};
    vec3 fill_color{0.12F}; ///< keeps faces turned from the sun readable
    vec3 ambient{0.06F};
};

/// What to draw this frame. The renderer only reads it.
struct FrameView {
    Camera camera{};
    /// What to draw. Instances of destroyed meshes are skipped.
    std::span<const MeshInstance> meshes{};
    Lighting lighting{};
    /// Lines, arrows and trails to draw over the scene. Null: none.
    const DebugDraw* debug = nullptr;
    /// Seconds; drives the stars' twinkle. Pass simulated time to freeze it on pause.
    f64 time = 0.0;
    /// Deep-space colour behind the stars (linear RGB; alpha ignored).
    vec4 background_color{0.004F, 0.006F, 0.02F, 1.0F};
    /// Nebula colour (linear RGB) and strength (alpha, 0 = none).
    vec4 nebula_tint{0.20F, 0.08F, 0.30F, 0.5F};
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
    /// The last presented frame.
    u32 draws = 0;
    u64 triangles = 0;
    u32 pipeline_binds = 0;
    u32 debug_lines = 0;
    /// Meshes alive, and bytes uploaded to the GPU so far.
    usize meshes = 0;
    u64 uploaded_bytes = 0;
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
    /// Free a mesh once the GPU has finished with it. Its handle goes stale at once.
    void destroy_mesh(MeshHandle mesh);
    [[nodiscard]] bool has_mesh(MeshHandle mesh) const noexcept;

    /// A material from a definition (validated; its pipeline is built now if it is the
    /// first to need it). `name` is for logs and debuggers.
    [[nodiscard]] Result<MaterialHandle> create_material(const MaterialDef& def,
                                                         std::string_view name);
    /// Change a material in place: instances using it change from the next frame. On
    /// failure (an invalid definition) the material is unchanged.
    [[nodiscard]] Result<> update_material(MaterialHandle material, const MaterialDef& def);
    /// Its instances fall back to the default material. The default cannot be destroyed.
    void destroy_material(MaterialHandle material);
    [[nodiscard]] bool has_material(MaterialHandle material) const noexcept;
    /// White lambert: what instances without a (live) material use.
    [[nodiscard]] MaterialHandle default_material() const noexcept;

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
