#include <plato/core/log.hpp>
#include <plato/platform/platform.hpp>
#include <plato/platform/window.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <string>
#include <utility>

namespace plato {

Result<Window> Window::create(const Platform& platform, const WindowDesc& desc) {
    if (!platform.has_video()) {
        return fail(ErrorCode::Unsupported, "cannot create a window: platform has no video");
    }

    SDL_WindowFlags flags = SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (desc.resizable) {
        flags |= SDL_WINDOW_RESIZABLE;
    }
    if (desc.vulkan) {
        flags |= SDL_WINDOW_VULKAN;
    }

    SDL_Window* window = SDL_CreateWindow(desc.title.c_str(), desc.width, desc.height, flags);
    if (window == nullptr) {
        return fail(ErrorCode::Unsupported, "SDL_CreateWindow failed: {}", SDL_GetError());
    }

    Window result(window);
    const ivec2 pixels = result.size_in_pixels();
    PLATO_LOG_INFO("Window '{}' created: {}x{} ({}x{} pixels, scale {:.2f})", desc.title,
                   desc.width, desc.height, pixels.x, pixels.y, result.display_scale());
    return result;
}

Window::~Window() {
    if (window_ != nullptr) {
        SDL_DestroyWindow(window_);
    }
}

Window::Window(Window&& other) noexcept
    : window_(std::exchange(other.window_, nullptr)) {}

Window& Window::operator=(Window&& other) noexcept {
    if (this != &other) {
        if (window_ != nullptr) {
            SDL_DestroyWindow(window_);
        }
        window_ = std::exchange(other.window_, nullptr);
    }
    return *this;
}

u32 Window::id() const noexcept {
    return SDL_GetWindowID(window_);
}

ivec2 Window::size() const noexcept {
    int width = 0;
    int height = 0;
    SDL_GetWindowSize(window_, &width, &height);
    return {width, height};
}

ivec2 Window::size_in_pixels() const noexcept {
    int width = 0;
    int height = 0;
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    return {width, height};
}

f32 Window::display_scale() const noexcept {
    const f32 scale = SDL_GetWindowDisplayScale(window_);
    return scale > 0.0F ? scale : 1.0F;
}

bool Window::minimized() const noexcept {
    return (SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) != 0;
}

void Window::set_title(std::string_view title) {
    const std::string terminated(title);
    SDL_SetWindowTitle(window_, terminated.c_str());
}

void Window::set_size(ivec2 size) noexcept {
    if (!SDL_SetWindowSize(window_, size.x, size.y)) {
        PLATO_LOG_WARN("Could not resize the window: {}", SDL_GetError());
    }
}

void Window::minimize() noexcept {
    if (!SDL_MinimizeWindow(window_)) {
        PLATO_LOG_WARN("Could not minimize the window: {}", SDL_GetError());
    }
}

void Window::restore() noexcept {
    if (!SDL_RestoreWindow(window_)) {
        PLATO_LOG_WARN("Could not restore the window: {}", SDL_GetError());
    }
}

void Window::set_relative_mouse_mode(bool enabled) noexcept {
    if (!SDL_SetWindowRelativeMouseMode(window_, enabled)) {
        PLATO_LOG_WARN("Could not set relative mouse mode: {}", SDL_GetError());
    }
}

bool Window::relative_mouse_mode() const noexcept {
    return SDL_GetWindowRelativeMouseMode(window_);
}

std::span<const char* const> Window::vulkan_instance_extensions() const noexcept {
    Uint32 count = 0;
    const char* const* names = SDL_Vulkan_GetInstanceExtensions(&count);
    if (names == nullptr) {
        PLATO_LOG_ERROR("SDL_Vulkan_GetInstanceExtensions failed: {}", SDL_GetError());
        return {};
    }
    return {names, count};
}

Result<VkSurfaceKHR_T*> Window::create_vulkan_surface(VkInstance_T* instance) const {
    VkSurfaceKHR surface = nullptr;
    if (!SDL_Vulkan_CreateSurface(window_, instance, nullptr, &surface)) {
        return fail(ErrorCode::Unsupported, "SDL_Vulkan_CreateSurface failed: {}", SDL_GetError());
    }
    return surface;
}

} // namespace plato
