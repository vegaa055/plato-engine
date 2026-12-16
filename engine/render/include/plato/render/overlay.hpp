// Overlay: something drawn over the finished frame, such as the debug UI.
//
// The renderer knows nothing about what an overlay draws: it opens a colour-only
// rendering pass on the swapchain image (loading what the scene drew), labels and times
// it, and calls record(). This keeps UI libraries out of plato::render: plato::ui
// implements Overlay for Dear ImGui.
#pragma once

#include <plato/rhi/vulkan.hpp>

namespace plato::render {

struct OverlayTarget {
    VkCommandBuffer cmd = VK_NULL_HANDLE; ///< Inside dynamic rendering, colour only.
    VkExtent2D extent{};
    VkFormat format = VK_FORMAT_UNDEFINED; ///< The colour attachment's (sRGB swapchain).
};

class Overlay {
public:
    Overlay() = default;
    virtual ~Overlay() = default;
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;
    Overlay(Overlay&&) = delete;
    Overlay& operator=(Overlay&&) = delete;

    /// Record draw commands. Viewport and scissor are not set: set your own.
    virtual void record(const OverlayTarget& target) = 0;
};

} // namespace plato::render
