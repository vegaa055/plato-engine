// DebugUi: Dear ImGui on Plato's platform layer and renderer.
//
//   auto ui = ui::DebugUi::create(platform, window, renderer);
//   per frame, in render():
//       ui->begin_frame();
//       ImGui::Begin("Stats"); ... ImGui::End();
//       ui->end_frame();
//       renderer.draw({..., .overlay = ui->overlay()});
//
// SDL events reach ImGui through the platform layer's raw event hook. ImGui draws in
// the renderer's overlay pass, with the official SDL3 and Vulkan backends (functions
// through volk, dynamic rendering). Colours are converted for the sRGB swapchain, so
// they look as ImGui's styles intend.
//
// Input is shared, not split: the game still receives every event. Before handing
// input to game actions, check wants_mouse() / wants_keyboard() and hide those devices
// (InputState::hide_mouse / hide_keyboard). One DebugUi at a time: ImGui's context is
// global.
#pragma once

#include <plato/core/result.hpp>
#include <plato/render/overlay.hpp>

#include <memory>

namespace plato {
class Platform;
class Window;
namespace render {
class Renderer;
}
} // namespace plato

namespace plato::ui {

class DebugUi {
public:
    /// `platform`, `window` and `renderer` must outlive the DebugUi.
    [[nodiscard]] static Result<DebugUi> create(Platform& platform, const Window& window,
                                                render::Renderer& renderer);

    ~DebugUi();
    DebugUi(DebugUi&& other) noexcept;
    DebugUi& operator=(DebugUi&& other) noexcept;
    DebugUi(const DebugUi&) = delete;
    DebugUi& operator=(const DebugUi&) = delete;

    /// Start building this frame's UI (ImGui::NewFrame). Every begin_frame needs an
    /// end_frame before the next.
    void begin_frame();
    /// Finish it (ImGui::Render). The overlay then draws it.
    void end_frame();

    /// Draws the UI built by the last end_frame. Pass to FrameView::overlay.
    [[nodiscard]] render::Overlay* overlay() noexcept;

    /// ImGui is using the mouse (hovering or dragging one of its windows) or the
    /// keyboard (typing into a field). As of the last begin_frame.
    [[nodiscard]] bool wants_mouse() const noexcept;
    [[nodiscard]] bool wants_keyboard() const noexcept;

    /// Off: ImGui ignores the mouse entirely, e.g. while the mouse flies a camera.
    void set_mouse_enabled(bool enabled) noexcept;

private:
    struct Impl;
    explicit DebugUi(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

/// ImGui's styles are written for a non-sRGB target. Drawing them into an sRGB
/// swapchain brightens every colour; this converts the current style's colours to
/// linear so they come out as designed.
void convert_style_to_linear() noexcept;

} // namespace plato::ui
