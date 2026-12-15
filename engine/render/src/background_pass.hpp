// BackgroundPass: the procedural starfield (shaders/background.slang), drawn as one
// fullscreen triangle before anything else.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/pipeline.hpp>

namespace plato::rhi {
class DeletionQueue;
}

namespace plato::render {

class ShaderLibrary;

/// Mirrors BackgroundConstants in background.slang. The pipeline checks the size
/// against the shader's reflected push-constant block, so a mismatch is an error at
/// load (or reload) time, not garbage on screen.
struct BackgroundConstants {
    vec4 base_color;      ///< rgb: deep-space colour (linear)
    vec4 tint;            ///< rgb: nebula colour, a: nebula strength
    vec4 layer_offsets01; ///< star layers 0 and 1: offset in cells (xy, zw)
    vec4 layer_offset2;   ///< xy: star layer 2 offset in cells, z: time in seconds
    vec2 resolution;      ///< pixels
    vec2 unused;
};
static_assert(sizeof(BackgroundConstants) == 80);

/// The per-frame constants for `view` on a `resolution`-pixel target. The camera
/// position (double precision, metres) becomes small wrapped offsets here, on the CPU.
[[nodiscard]] BackgroundConstants make_background_constants(const FrameView& view,
                                                            vec2 resolution) noexcept;

class BackgroundPass {
public:
    /// Fails if the shader is missing or does not match BackgroundConstants.
    [[nodiscard]] static Result<BackgroundPass> create(const rhi::Device& device,
                                                       ShaderLibrary& shaders, VkFormat format);

    /// Build a new pipeline (after a shader reload, or for a new target format). On
    /// success the old one is retired through `deletions` at `safe_after`; on failure
    /// the old one stays and keeps drawing.
    [[nodiscard]] Result<void> rebuild(VkFormat format, rhi::DeletionQueue& deletions,
                                       u64 safe_after);

    /// Inside dynamic rendering to a `extent`-sized target of format() format.
    void record(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view) const;

    [[nodiscard]] VkFormat format() const noexcept { return format_; }

private:
    BackgroundPass(const rhi::Device& device, const rhi::ShaderModule& shader) noexcept
        : device_(&device)
        , shader_(&shader) {}

    [[nodiscard]] Result<rhi::GraphicsPipeline> build(VkFormat format) const;

    const rhi::Device* device_;
    const rhi::ShaderModule* shader_; ///< Owned by the ShaderLibrary; replaced on reload.
    rhi::GraphicsPipeline pipeline_;
    VkFormat format_ = VK_FORMAT_UNDEFINED;
};

} // namespace plato::render
