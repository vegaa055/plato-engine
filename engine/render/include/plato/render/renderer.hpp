// Renderer: owns the GPU device and the window's swapchain, and draws frames.
//
// Phase 1.1 draws the simplest possible frame: clear the screen to a colour. It already
// follows the shape every later frame keeps:
//
//   wait for the previous frame's fence -> acquire a swapchain image -> record commands
//   (barrier, dynamic rendering, barrier) -> submit -> present
//
// One frame is in flight (the CPU waits for the GPU each frame). Phase 1.2 adds N
// frames in flight, per-frame resources and deferred deletion.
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
};

/// What happened to one frame.
enum class FrameStatus : u8 {
    Presented,
    Skipped, ///< Nothing drawn: minimized window, or the swapchain was being rebuilt.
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

    [[nodiscard]] const rhi::Device& device() const noexcept;
    [[nodiscard]] u64 frames_presented() const noexcept;
    [[nodiscard]] u32 swapchain_rebuilds() const noexcept;

private:
    struct Impl;
    explicit Renderer(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace render
} // namespace plato
