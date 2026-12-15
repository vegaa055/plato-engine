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
//     nothing and rebuilds nothing.
//
// Per frame: wait for the slot -> collect deletions -> rebuild if needed -> acquire ->
// record (barrier, dynamic rendering, barrier) -> submit -> present.
//
// The renderer only observes: it reads what it is given and never writes simulation
// state.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/device.hpp>

#include <memory>

namespace plato {

class Window;

namespace render {

struct RendererDesc {
    rhi::DeviceDesc device;
    bool vsync = true;
    /// 1 = CPU and GPU take turns; 2 = they overlap (the usual choice); up to 4.
    u32 frames_in_flight = 2;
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

    /// Clear the window to `color` (linear RGB, alpha ignored) and present it.
    /// Errors are unrecoverable (device lost and the like).
    [[nodiscard]] Result<FrameStatus> draw_clear(const vec4& color);

    /// Switch vsync; the swapchain is rebuilt on the next frame.
    void set_vsync(bool vsync) noexcept;
    [[nodiscard]] bool vsync() const noexcept;

    [[nodiscard]] const rhi::Device& device() const noexcept;
    [[nodiscard]] RendererStats stats() const noexcept;

private:
    struct Impl;
    explicit Renderer(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace render
} // namespace plato
