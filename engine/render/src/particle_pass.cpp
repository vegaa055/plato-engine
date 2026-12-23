#include "particle_pass.hpp"

#include <utility>

namespace plato::render {

ParticleConstants make_particle_constants(const ParticleView& cloud, const Camera& camera,
                                          vec2 resolution) noexcept {
    const dvec3 eye =
        glm::conjugate(cloud.orientation) * (camera.position - cloud.position) / cloud.scale;
    const vec3 high(eye);
    return {.clip_from_cloud = camera.projection(resolution.x / resolution.y) *
                               camera.view_rotation() * mat4(glm::mat4_cast(cloud.orientation)),
            .places = cloud.places,
            .motions = cloud.motions,
            .camera = high,
            .ahead = cloud.ahead,
            .camera_low = vec3(eye - dvec3(high)),
            .scale = static_cast<f32>(cloud.scale),
            .resolution = resolution,
            .size = cloud.size,
            .brightness = cloud.brightness};
}

GpuParticleCloud make_particle_cloud(const ParticleView& cloud, const Camera& camera,
                                     vec2 resolution, VkDeviceAddress space) noexcept {
    const mat3 axes(glm::mat3_cast(cloud.orientation));
    return {.shown = make_particle_constants(cloud, camera, resolution),
            .axis_x = vec4(axes[0], 0.0F),
            .axis_y = vec4(axes[1], 0.0F),
            .axis_z = vec4(axes[2], 0.0F),
            .space = space,
            .sunlit = space != 0 ? 1U : 0U};
}

Result<ParticlePass> ParticlePass::create(const rhi::Device& device, ShaderLibrary& shaders,
                                          VkFormat color, VkFormat depth) {
    auto pipeline = ShaderPipeline::create(device, shaders,
                                           {.shader = "particles",
                                            .name = "Particles",
                                            .push_constant_size = sizeof(ParticlePush),
                                            .depth_test = true,
                                            .depth_write = false,
                                            .blend = rhi::BlendMode::Additive},
                                           color, depth);
    if (!pipeline) {
        return std::unexpected(std::move(pipeline.error()));
    }
    return ParticlePass(std::move(*pipeline));
}

u32 ParticlePass::record(VkCommandBuffer cmd, const FrameView& view, VkDeviceAddress clouds) const {
    const rhi::GraphicsPipeline& pipeline = pipeline_.pipeline();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    u32 drawn = 0;
    for (usize i = 0; i < view.particles.size(); ++i) {
        const ParticleView& cloud = view.particles[i];
        if (cloud.count == 0 || cloud.brightness <= 0.0F) {
            continue;
        }
        const ParticlePush constants{.cloud = clouds + i * sizeof(GpuParticleCloud)};
        pipeline.push(cmd, &constants, sizeof(constants));
        vkCmdDraw(cmd, cloud.count * 6, 1, 0, 0);
        drawn += cloud.count;
    }
    return drawn;
}

} // namespace plato::render
