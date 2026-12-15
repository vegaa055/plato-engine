#include "background_pass.hpp"

#include <cmath>

namespace plato::render {

BackgroundConstants make_background_constants(const FrameView& view, vec2 resolution) noexcept {
    const Camera& camera = view.camera;
    const f32 aspect = resolution.y > 0.0F ? resolution.x / resolution.y : 1.0F;
    const auto tan_half = static_cast<f32>(std::tan(camera.vertical_fov * 0.5));
    // Directions only: unit vectors are as exact in float as in double.
    return {.base_color = view.background_color,
            .tint = view.nebula_tint,
            .camera_right = vec4(vec3(camera.right()) * (tan_half * aspect), 0.0F),
            .camera_up = vec4(vec3(camera.up()) * tan_half, 0.0F),
            .camera_forward = vec4(vec3(camera.forward()), static_cast<f32>(view.time)),
            .resolution = resolution,
            .pixel_angle = resolution.y > 0.0F ? 2.0F * tan_half / resolution.y : 0.0F,
            .unused = 0.0F};
}

Result<BackgroundPass> BackgroundPass::create(const rhi::Device& device, ShaderLibrary& shaders,
                                              VkFormat color, VkFormat depth) {
    auto pipeline = ShaderPipeline::create(device, shaders,
                                           {.shader = "background",
                                            .name = "Background",
                                            .push_constant_size = sizeof(BackgroundConstants),
                                            .vertex_stride = 0,
                                            .vertex_attributes = {},
                                            .depth_test = false, // behind everything
                                            .depth_write = false,
                                            .cull_mode = VK_CULL_MODE_NONE},
                                           color, depth);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    return BackgroundPass(std::move(*pipeline));
}

void BackgroundPass::record(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view) const {
    const rhi::GraphicsPipeline& pipeline = pipeline_.pipeline();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    const BackgroundConstants constants = make_background_constants(
        view, vec2(static_cast<f32>(extent.width), static_cast<f32>(extent.height)));
    pipeline.push(cmd, &constants, sizeof(constants));
    vkCmdDraw(cmd, 3, 1, 0, 0); // one triangle covering the screen
}

} // namespace plato::render
