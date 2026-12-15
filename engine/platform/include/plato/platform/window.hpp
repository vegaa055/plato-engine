// Window: one OS window. Move-only; the window closes when this is destroyed.
//
// Sizes come in two units. Logical size is what the OS calls the window size;
// pixel size is the drawable surface, which is larger on high-DPI displays. Render
// targets use pixel size; UI layout uses logical size and display_scale().
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <span>
#include <string>
#include <string_view>

// Forward declarations of SDL and Vulkan handle types, so this header needs neither.
// VkSurfaceKHR is `VkSurfaceKHR_T*` on 64-bit targets, the only ones Plato builds for.
struct SDL_Window;     // NOLINT(readability-identifier-naming): SDL's own name
struct VkInstance_T;   // NOLINT(readability-identifier-naming): Vulkan's own name
struct VkSurfaceKHR_T; // NOLINT(readability-identifier-naming): Vulkan's own name

namespace plato {

class Platform;

struct WindowDesc {
    std::string title = "Plato Engine";
    i32 width = 1280; ///< Logical size.
    i32 height = 720;
    bool resizable = true;
    bool vulkan = false; ///< Create the window for Vulkan rendering (Phase 1).
};

class Window {
public:
    /// Requires a platform created with `video = true`.
    [[nodiscard]] static Result<Window> create(const Platform& platform, const WindowDesc& desc);

    ~Window();
    Window(Window&& other) noexcept;
    Window& operator=(Window&& other) noexcept;
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    /// Matches WindowEvent::window_id.
    [[nodiscard]] u32 id() const noexcept;
    [[nodiscard]] ivec2 size() const noexcept;
    [[nodiscard]] ivec2 size_in_pixels() const noexcept;
    /// Pixels per logical unit, e.g. 1.5 at 150% display scaling.
    [[nodiscard]] f32 display_scale() const noexcept;
    [[nodiscard]] bool minimized() const noexcept;

    void set_title(std::string_view title);
    /// Request a new logical size. The OS may adjust it; the change arrives as a
    /// Resized event and is visible in size() once processed.
    void set_size(ivec2 size) noexcept;
    void minimize() noexcept;
    void restore() noexcept;
    /// Hide and lock the cursor and report only motion: for mouse-look cameras.
    void set_relative_mouse_mode(bool enabled) noexcept;
    [[nodiscard]] bool relative_mouse_mode() const noexcept;

    /// Instance extensions a Vulkan surface for this window needs (VK_KHR_surface plus
    /// the OS-specific one). Requires a window created with `vulkan = true`.
    [[nodiscard]] std::span<const char* const> vulkan_instance_extensions() const noexcept;
    /// Create a VkSurfaceKHR for this window. The caller owns it and must destroy it
    /// (vkDestroySurfaceKHR) before the instance. Requires `vulkan = true`.
    [[nodiscard]] Result<VkSurfaceKHR_T*> create_vulkan_surface(VkInstance_T* instance) const;

    [[nodiscard]] SDL_Window* sdl_window() const noexcept { return window_; }

private:
    explicit Window(SDL_Window* window) noexcept
        : window_(window) {}

    SDL_Window* window_ = nullptr;
};

} // namespace plato
