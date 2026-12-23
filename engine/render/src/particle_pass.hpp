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

/// How one cloud is shown.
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

/// Mirrors ParticleCloud in particles.slang.
struct GpuParticleCloud {
    ParticleConstants shown;
    vec4 axis_x{1.0F, 0.0F, 0.0F, 0.0F}; ///< the cloud's axes in the world
    vec4 axis_y{0.0F, 1.0F, 0.0F, 0.0F};
    vec4 axis_z{0.0F, 0.0F, 1.0F, 0.0F};
    VkDeviceAddress space = 0; ///< what the sun's light comes past
    u32 sunlit = 0;            ///< whether there is one
    u32 reserved = 0;
};
static_assert(sizeof(GpuParticleCloud) == 192);

/// The push constants (8 bytes, checked through reflection).
struct ParticlePush {
    VkDeviceAddress cloud = 0;
};

/// The constants that show `cloud` to `camera` on a `resolution`-pixel target.
[[nodiscard]] ParticleConstants
make_particle_constants(const ParticleView& cloud, const Camera& camera, vec2 resolution) noexcept;
[[nodiscard]] GpuParticleCloud make_particle_cloud(const ParticleView& cloud, const Camera& camera,
                                                   vec2 resolution, VkDeviceAddress space) noexcept;

class ParticlePass {
public:
    [[nodiscard]] static Result<ParticlePass>
    create(const rhi::Device& device, ShaderLibrary& shaders, VkFormat color, VkFormat depth);

    /// Inside dynamic rendering with the depth the meshes drew into. `clouds`: a
    /// GpuParticleCloud for each of the view's. Returns how many particles were drawn.
    u32 record(VkCommandBuffer cmd, const FrameView& view, VkDeviceAddress clouds) const;

    [[nodiscard]] ShaderPipeline& pipeline() noexcept { return pipeline_; }

private:
    explicit ParticlePass(ShaderPipeline pipeline) noexcept
        : pipeline_(std::move(pipeline)) {}

    ShaderPipeline pipeline_;
};

} // namespace plato::render
