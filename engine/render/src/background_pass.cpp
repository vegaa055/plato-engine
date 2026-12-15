#include "background_pass.hpp"

#include <plato/render/shader_library.hpp>
#include <plato/rhi/deletion_queue.hpp>

#include <cmath>

namespace plato::render {
namespace {

// Must match background.slang: the patterns repeat every 256 cells.
constexpr f64 pattern_period = 256.0;

struct StarLayer {
    f64 cell_px;          ///< Star cell size on screen.
    f64 pixels_per_metre; ///< Parallax: nearer layers move faster.
};
constexpr StarLayer layers[3] = {{.cell_px = 40.0, .pixels_per_metre = 4.0},
                                 {.cell_px = 64.0, .pixels_per_metre = 2.0},
                                 {.cell_px = 96.0, .pixels_per_metre = 1.0}};

/// The layer's offset in cells, wrapped to [0, period) in double precision, so the
/// float the GPU gets stays small (and exact enough) however far the camera goes.
vec2 layer_offset(const dvec3& camera, const StarLayer& layer) noexcept {
    const f64 scale = layer.pixels_per_metre / layer.cell_px;
    // Screen y points down; world y points up.
    const dvec2 cells(camera.x * scale, -camera.y * scale);
    const dvec2 wrapped = cells - pattern_period * glm::floor(cells / pattern_period);
    return vec2(wrapped);
}

} // namespace

BackgroundConstants make_background_constants(const FrameView& view, vec2 resolution) noexcept {
    const vec2 near = layer_offset(view.camera_position, layers[0]);
    const vec2 middle = layer_offset(view.camera_position, layers[1]);
    const vec2 far = layer_offset(view.camera_position, layers[2]);
    return {.base_color = view.background_color,
            .tint = view.nebula_tint,
            .layer_offsets01 = vec4(near, middle),
            .layer_offset2 = vec4(far, static_cast<f32>(view.time), 0.0F),
            .resolution = resolution,
            .unused = vec2(0.0F)};
}

Result<BackgroundPass> BackgroundPass::create(const rhi::Device& device, ShaderLibrary& shaders,
                                              VkFormat format) {
    auto shader = shaders.load("background");
    if (!shader) {
        return std::unexpected(shader.error());
    }
    BackgroundPass pass(device, **shader);
    auto pipeline = pass.build(format);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    pass.pipeline_ = std::move(*pipeline);
    pass.format_ = format;
    return pass;
}

Result<rhi::GraphicsPipeline> BackgroundPass::build(VkFormat format) const {
    const rhi::ShaderStage stages[] = {{.module = shader_, .entry_point = "vs_main"},
                                       {.module = shader_, .entry_point = "fs_main"}};
    const VkFormat formats[] = {format};
    auto pipeline =
        rhi::GraphicsPipeline::create(*device_, {.name = "Background",
                                                 .stages = stages,
                                                 .color_formats = formats,
                                                 .depth_format = VK_FORMAT_UNDEFINED,
                                                 .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
                                                 .cull_mode = VK_CULL_MODE_NONE,
                                                 .blend = rhi::BlendMode::Opaque});
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    // The C++ struct and the shader's block must agree, byte for byte.
    const u32 shader_size = pipeline->push_constants().size;
    if (shader_size != sizeof(BackgroundConstants)) {
        return fail(ErrorCode::InvalidData,
                    "background shader's push constants are {} bytes; BackgroundConstants in C++ "
                    "is {} bytes",
                    shader_size, sizeof(BackgroundConstants));
    }
    return pipeline;
}

Result<void> BackgroundPass::rebuild(VkFormat format, rhi::DeletionQueue& deletions,
                                     u64 safe_after) {
    auto pipeline = build(format);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    // Frames already submitted may still use the old pipeline.
    deletions.push(safe_after, [old = std::move(pipeline_)]() mutable { old = {}; });
    pipeline_ = std::move(*pipeline);
    format_ = format;
    return {};
}

void BackgroundPass::record(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view) const {
    const VkViewport viewport{.x = 0.0F,
                              .y = 0.0F,
                              .width = static_cast<f32>(extent.width),
                              .height = static_cast<f32>(extent.height),
                              .minDepth = 0.0F,
                              .maxDepth = 1.0F};
    const VkRect2D scissor{.offset = {0, 0}, .extent = extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_.handle());

    const BackgroundConstants constants =
        make_background_constants(view, vec2(viewport.width, viewport.height));
    pipeline_.push(cmd, &constants, sizeof(constants));
    vkCmdDraw(cmd, 3, 1, 0, 0); // one triangle covering the screen
}

} // namespace plato::render
