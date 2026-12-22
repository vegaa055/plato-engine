// ParticlePass: draws a FrameView's particle clouds (shaders/particles.slang) after the
// meshes, in the same rendering: tested against their depth, added to what is there.
// Internal to plato::render.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/render/particles.hpp>
#include <plato/render/renderer.hpp>

#include "shader_pipeline.hpp"

namespace plato::render {

/// The push constants (128 bytes, all that Vulkan promises; checked through reflection).
struct ParticleConstants {
    mat4 clip_from_cloud{1.0F};
    VkDeviceAddress places = 0;
    VkDeviceAddress motions = 0;
    vec3 camera{0.0F};
    f32 ahead = 0.0F;
    vec3 camera_low{0.0F};
    f32 scale = 1.0F;
    vec2 resolution{0.0F};
    f32 size = 1.0F;
    f32 brightness = 1.0F;
};
static_assert(sizeof(ParticleConstants) == 128);

/// The constants that show `cloud` to `camera` on a `resolution`-pixel target.
[[nodiscard]] ParticleConstants
make_particle_constants(const ParticleView& cloud, const Camera& camera, vec2 resolution) noexcept;

class ParticlePass {
public:
    [[nodiscard]] static Result<ParticlePass>
    create(const rhi::Device& device, ShaderLibrary& shaders, VkFormat color, VkFormat depth);

    /// Inside dynamic rendering with the depth the meshes drew into. Returns how many
    /// particles were drawn.
    u32 record(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view) const;

    [[nodiscard]] ShaderPipeline& pipeline() noexcept { return pipeline_; }

private:
    explicit ParticlePass(ShaderPipeline pipeline) noexcept
        : pipeline_(std::move(pipeline)) {}

    ShaderPipeline pipeline_;
};

} // namespace plato::render
