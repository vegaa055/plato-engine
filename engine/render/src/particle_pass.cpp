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

Result<ParticlePass> ParticlePass::create(const rhi::Device& device, ShaderLibrary& shaders,
                                          VkFormat color, VkFormat depth) {
    auto pipeline = ShaderPipeline::create(device, shaders,
                                           {.shader = "particles",
                                            .name = "Particles",
                                            .push_constant_size = sizeof(ParticleConstants),
                                            .depth_test = true,
                                            .depth_write = false,
                                            .blend = rhi::BlendMode::Additive},
                                           color, depth);
    if (!pipeline) {
        return std::unexpected(std::move(pipeline.error()));
    }
    return ParticlePass(std::move(*pipeline));
}

u32 ParticlePass::record(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view) const {
    const rhi::GraphicsPipeline& pipeline = pipeline_.pipeline();
    const vec2 resolution(static_cast<f32>(extent.width), static_cast<f32>(extent.height));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    u32 drawn = 0;
    for (const ParticleView& cloud : view.particles) {
        if (cloud.count == 0 || cloud.brightness <= 0.0F) {
            continue;
        }
        const ParticleConstants constants = make_particle_constants(cloud, view.camera, resolution);
        pipeline.push(cmd, &constants, sizeof(constants));
        vkCmdDraw(cmd, cloud.count * 6, 1, 0, 0);
        drawn += cloud.count;
    }
    return drawn;
}

} // namespace plato::render
