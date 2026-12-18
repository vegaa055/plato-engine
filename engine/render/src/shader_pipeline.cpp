#include "shader_pipeline.hpp"

#include <plato/render/shader_library.hpp>
#include <plato/rhi/deletion_queue.hpp>

#include <span>
#include <utility>

namespace plato::render {

Result<ShaderPipeline> ShaderPipeline::create(const rhi::Device& device, ShaderLibrary& shaders,
                                              ShaderPipelineConfig config, VkFormat color_format,
                                              VkFormat depth_format) {
    auto shader = shaders.load(config.shader);
    if (!shader) {
        return std::unexpected(shader.error());
    }
    ShaderPipeline result(device, **shader, std::move(config));
    auto pipeline = result.build(color_format, depth_format);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    result.pipeline_ = std::move(*pipeline);
    result.color_format_ = color_format;
    result.depth_format_ = depth_format;
    return result;
}

Result<rhi::GraphicsPipeline> ShaderPipeline::build(VkFormat color_format,
                                                    VkFormat depth_format) const {
    const rhi::ShaderStage stages[] = {{.module = shader_, .entry_point = config_.vertex_entry},
                                       {.module = shader_, .entry_point = config_.fragment_entry}};
    const VkFormat formats[] = {color_format};
    const usize stage_count = config_.fragment_entry.empty() ? 1 : 2;
    auto pipeline = rhi::GraphicsPipeline::create(
        *device_, {.name = config_.name,
                   .stages = std::span(stages, stage_count),
                   .color_formats = config_.depth_only ? std::span<const VkFormat>{}
                                                       : std::span<const VkFormat>(formats),
                   .vertex_layout = {.stride = config_.vertex_stride,
                                     .attributes = config_.vertex_attributes},
                   .depth_format = depth_format,
                   .depth_test = config_.depth_test,
                   .depth_write = config_.depth_write,
                   .depth_compare = VK_COMPARE_OP_GREATER_OR_EQUAL,
                   .topology = config_.topology,
                   .cull_mode = config_.cull_mode,
                   .blend = config_.blend,
                   .depth_bias_constant = config_.depth_bias_constant,
                   .depth_bias_slope = config_.depth_bias_slope});
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    // The C++ struct and the shader's block must agree, byte for byte.
    if (pipeline->push_constants().size != config_.push_constant_size) {
        return fail(ErrorCode::InvalidData,
                    "shader '{}' has {} bytes of push constants; the C++ side has {}",
                    config_.shader, pipeline->push_constants().size, config_.push_constant_size);
    }
    return pipeline;
}

Result<void> ShaderPipeline::rebuild(VkFormat color_format, VkFormat depth_format,
                                     rhi::DeletionQueue& deletions, u64 safe_after) {
    auto pipeline = build(color_format, depth_format);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    // Frames already submitted may still use the old pipeline.
    deletions.push(safe_after, [old = std::move(pipeline_)]() mutable { old = {}; });
    pipeline_ = std::move(*pipeline);
    color_format_ = color_format;
    depth_format_ = depth_format;
    return {};
}

} // namespace plato::render
