#include "debug_pass.hpp"

#include <algorithm>
#include <cstring>

namespace plato::render {

namespace {

ShaderPipelineConfig line_config(bool depth_test) {
    return {.shader = "debug",
            .name = depth_test ? "Debug lines" : "Debug lines (over everything)",
            .push_constant_size = sizeof(DebugConstants),
            .vertex_stride = 0, // the shader reads its vertices through a pointer
            .vertex_attributes = {},
            .depth_test = depth_test,
            .depth_write = false,
            .cull_mode = VK_CULL_MODE_NONE,
            .blend = rhi::BlendMode::Alpha,
            .topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST};
}

} // namespace

void make_debug_vertices(std::span<const DebugLine> lines, const dvec3& camera,
                         std::vector<DebugVertex>& out) {
    out.reserve(out.size() + lines.size() * 2);
    for (const DebugLine& line : lines) {
        out.push_back({.position = vec3(line.a - camera), .color = line.color_a});
        out.push_back({.position = vec3(line.b - camera), .color = line.color_b});
    }
}

Result<DebugPass> DebugPass::create(const rhi::Device& device, ShaderLibrary& shaders,
                                    VkFormat color, VkFormat depth) {
    auto tested = ShaderPipeline::create(device, shaders, line_config(true), color, depth);
    if (!tested) {
        return std::unexpected(std::move(tested.error()));
    }
    auto overlay = ShaderPipeline::create(device, shaders, line_config(false), color, depth);
    if (!overlay) {
        return std::unexpected(std::move(overlay.error()));
    }
    return DebugPass(device, std::move(*tested), std::move(*overlay));
}

Result<u32> DebugPass::record(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view,
                              rhi::Buffer& frame_buffer) {
    if (view.debug == nullptr || view.debug->line_count() == 0) {
        return 0U;
    }
    vertices_.clear();
    make_debug_vertices(view.debug->lines(DepthTest::On), view.camera.position, vertices_);
    const auto tested_vertices = static_cast<u32>(vertices_.size());
    make_debug_vertices(view.debug->lines(DepthTest::Off), view.camera.position, vertices_);
    const auto overlay_vertices = static_cast<u32>(vertices_.size()) - tested_vertices;

    const u64 bytes = vertices_.size() * sizeof(DebugVertex);
    if (frame_buffer.size() < bytes) {
        auto grown =
            rhi::Buffer::create(*device_, {.name = "Debug lines",
                                           .size = std::max<u64>(bytes + bytes / 2, 64 * 1024),
                                           .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = rhi::MemoryUsage::Upload});
        if (!grown) {
            return std::unexpected(std::move(grown.error()));
        }
        frame_buffer = std::move(*grown);
    }
    std::memcpy(frame_buffer.mapped().data(), vertices_.data(), bytes);

    const f32 aspect = static_cast<f32>(extent.width) / static_cast<f32>(extent.height);
    DebugConstants constants{.clip_from_world =
                                 view.camera.projection(aspect) * view.camera.view_rotation(),
                             .vertices = frame_buffer.device_address(),
                             .first = 0,
                             .brightness = 1.0F - std::clamp(view.fade, 0.0F, 1.0F)};
    const auto draw = [&](const ShaderPipeline& pipeline, u32 first, u32 count) {
        if (count == 0) {
            return;
        }
        const rhi::GraphicsPipeline& p = pipeline.pipeline();
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.handle());
        constants.first = first;
        p.push(cmd, &constants, sizeof(constants));
        vkCmdDraw(cmd, count, 1, 0, 0);
    };
    draw(tested_, 0, tested_vertices);
    draw(overlay_, tested_vertices, overlay_vertices);
    return static_cast<u32>(vertices_.size() / 2);
}

} // namespace plato::render
