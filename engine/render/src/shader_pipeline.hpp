// ShaderPipeline: a graphics pipeline built from one shader in the ShaderLibrary
// (entry points vs_main and fs_main unless the config names others), rebuilt when that shader is
// hot-reloaded or the render targets' formats change. ComputeShader is its like for compute.
// Internal to plato::render.
#pragma once

#include <plato/core/result.hpp>
#include <plato/rhi/pipeline.hpp>

#include <string>
#include <vector>

namespace plato::rhi {
class DeletionQueue;
}

namespace plato::render {

class ShaderLibrary;

struct ShaderPipelineConfig {
    std::string shader; ///< ShaderLibrary name, e.g. "mesh".
    std::string name;   ///< Debug name.
    /// sizeof the C++ push-constant struct; must equal the shader's block.
    u32 push_constant_size = 0;
    u32 vertex_stride = 0;
    std::vector<rhi::VertexAttribute> vertex_attributes{};
    bool depth_test = false;
    bool depth_write = false;
    VkCullModeFlags cull_mode = VK_CULL_MODE_NONE;
    rhi::BlendMode blend = rhi::BlendMode::Opaque;
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    std::string vertex_entry = "vs_main";
    /// Empty: no fragment stage (depth only).
    std::string fragment_entry = "fs_main";
    /// No colour attachment (depth only): the colour format passed in is ignored.
    bool depth_only = false;
    f32 depth_bias_constant = 0.0F;
    f32 depth_bias_slope = 0.0F;
};

class ShaderPipeline {
public:
    [[nodiscard]] static Result<ShaderPipeline>
    create(const rhi::Device& device, ShaderLibrary& shaders, ShaderPipelineConfig config,
           VkFormat color_format, VkFormat depth_format);

    /// Build anew for these formats. On success the old pipeline is retired through
    /// `deletions` at `safe_after`; on failure the old one stays and keeps drawing.
    [[nodiscard]] Result<void> rebuild(VkFormat color_format, VkFormat depth_format,
                                       rhi::DeletionQueue& deletions, u64 safe_after);

    [[nodiscard]] const rhi::GraphicsPipeline& pipeline() const noexcept { return pipeline_; }
    [[nodiscard]] const ShaderPipelineConfig& config() const noexcept { return config_; }
    [[nodiscard]] const std::string& shader_name() const noexcept { return config_.shader; }
    [[nodiscard]] VkFormat color_format() const noexcept { return color_format_; }
    [[nodiscard]] VkFormat depth_format() const noexcept { return depth_format_; }

private:
    ShaderPipeline(const rhi::Device& device, const rhi::ShaderModule& shader,
                   ShaderPipelineConfig config) noexcept
        : device_(&device)
        , shader_(&shader)
        , config_(std::move(config)) {}

    [[nodiscard]] Result<rhi::GraphicsPipeline> build(VkFormat color_format,
                                                      VkFormat depth_format) const;

    const rhi::Device* device_;
    const rhi::ShaderModule* shader_; ///< Owned by the ShaderLibrary; replaced on reload.
    ShaderPipelineConfig config_;
    rhi::GraphicsPipeline pipeline_;
    VkFormat color_format_ = VK_FORMAT_UNDEFINED;
    VkFormat depth_format_ = VK_FORMAT_UNDEFINED;
};

struct ComputeShaderConfig {
    std::string shader; ///< ShaderLibrary name, e.g. "cull".
    std::string entry;
    std::string name; ///< Debug name.
    /// sizeof the C++ push-constant struct; must equal the shader's block.
    u32 push_constant_size = 0;
};

/// The same for a compute pipeline.
class ComputeShader {
public:
    [[nodiscard]] static Result<ComputeShader>
    create(const rhi::Device& device, ShaderLibrary& shaders, ComputeShaderConfig config);

    /// Build anew. On success the old pipeline is retired through `deletions` at `safe_after`;
    /// on failure the old one stays. Refused if the shader's descriptor sets are other ones:
    /// sets that were made for them are kept.
    [[nodiscard]] Result<void> rebuild(rhi::DeletionQueue& deletions, u64 safe_after);

    [[nodiscard]] const rhi::ComputePipeline& pipeline() const noexcept { return pipeline_; }
    [[nodiscard]] const std::string& shader_name() const noexcept { return config_.shader; }

private:
    ComputeShader(const rhi::Device& device, const rhi::ShaderModule& shader,
                  ComputeShaderConfig config) noexcept
        : device_(&device)
        , shader_(&shader)
        , config_(std::move(config)) {}

    [[nodiscard]] Result<rhi::ComputePipeline> build() const;

    const rhi::Device* device_;
    const rhi::ShaderModule* shader_; ///< Owned by the ShaderLibrary; replaced on reload.
    ComputeShaderConfig config_;
    rhi::ComputePipeline pipeline_;
};

} // namespace plato::render
