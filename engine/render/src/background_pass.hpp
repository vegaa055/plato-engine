// BackgroundPass: the sky at infinity (shaders/background.slang), drawn as one
// fullscreen triangle before the scene. It depends only on the camera's orientation.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/render/renderer.hpp>

#include "shader_pipeline.hpp"

namespace plato::render {

/// Mirrors BackgroundConstants in background.slang; the pipeline checks the size
/// against the shader's reflected block, so a mismatch fails at load or reload time.
struct BackgroundConstants {
    vec4 base_color;     ///< rgb: deep-space colour (linear)
    vec4 tint;           ///< rgb: nebula colour, a: nebula strength
    vec4 camera_right;   ///< xyz: camera right * tan(fov/2) * aspect
    vec4 camera_up;      ///< xyz: camera up * tan(fov/2)
    vec4 camera_forward; ///< xyz: camera forward, w: time in seconds
    vec2 resolution;     ///< pixels
    f32 pixel_angle;     ///< radians per pixel (vertically)
    f32 unused;
};
static_assert(sizeof(BackgroundConstants) == 96);

/// The constants for `view` on a `resolution`-pixel target. Only the camera's
/// orientation matters: the sky is infinitely far away.
[[nodiscard]] BackgroundConstants make_background_constants(const FrameView& view,
                                                            vec2 resolution) noexcept;

class BackgroundPass {
public:
    [[nodiscard]] static Result<BackgroundPass>
    create(const rhi::Device& device, ShaderLibrary& shaders, VkFormat color, VkFormat depth);

    /// Inside dynamic rendering to an `extent`-sized target.
    void record(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view) const;

    [[nodiscard]] ShaderPipeline& pipeline() noexcept { return pipeline_; }

private:
    explicit BackgroundPass(ShaderPipeline pipeline) noexcept
        : pipeline_(std::move(pipeline)) {}

    ShaderPipeline pipeline_;
};

} // namespace plato::render
