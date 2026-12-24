// Pipelines built from shader reflection.
//
// The pipeline layout (descriptor set layouts and the push-constant range) comes from
// the shaders' reflection, merged across stages. Rendering is dynamic (no render pass
// objects); viewport and scissor are dynamic state, so a pipeline survives resizes.
//
// Compute pipelines are the same, with one stage and no fixed-function state.
//
// Vertex data is described in C++ (VertexLayout: stride, and per attribute its
// location, format and offset) and checked against the vertex shader's reflected
// inputs: every input the shader reads must be supplied, in the format it expects.
//
// Depth is reverse-Z (near = 1, far = 0): clear to 0 and keep the greater value.
// Floating-point precision is densest near 0, which reverse-Z spends on the distance,
// so precision stays useful from centimetres to planetary distances.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/shader.hpp>
#include <plato/rhi/vulkan.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace plato::rhi {

class Device;

/// One stage: a module and the entry point to run from it.
struct ShaderStage {
    const ShaderModule* module = nullptr;
    std::string_view entry_point;
};

struct VertexAttribute {
    u32 location = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
    u32 offset = 0; ///< Bytes from the start of the vertex.
};

/// One interleaved vertex buffer (binding 0).
struct VertexLayout {
    u32 stride = 0; ///< 0: no vertex buffer (e.g. a fullscreen triangle).
    std::span<const VertexAttribute> attributes{};
};

enum class BlendMode : u8 {
    Opaque,   ///< Overwrite.
    Alpha,    ///< Premultiplied alpha over.
    Additive, ///< Add (glows, stars).
    /// The fragment shader's second output (index 1 at location 0) says how much of each
    /// colour of what is there stays; its first is added. For air, and coloured glass.
    Filter,
    Keep, ///< Nothing: only depth is written (no fragment shader is needed).
};

struct GraphicsPipelineDesc {
    std::string_view name;
    std::span<const ShaderStage> stages;
    std::span<const VkFormat> color_formats;
    VertexLayout vertex_layout{};
    /// The render target's depth format (UNDEFINED: none). Must match the attachment
    /// even for pipelines that do not test depth.
    VkFormat depth_format = VK_FORMAT_UNDEFINED;
    bool depth_test = true;
    bool depth_write = true;
    /// Reverse-Z: nearer is greater.
    VkCompareOp depth_compare = VK_COMPARE_OP_GREATER_OR_EQUAL;
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    /// Counter-clockwise triangles (seen from outside) are the front faces.
    VkCullModeFlags cull_mode = VK_CULL_MODE_NONE;
    BlendMode blend = BlendMode::Opaque;
    /// Depth bias added to every fragment (shadow maps), in the depth format's units and
    /// per unit of depth slope. Reverse-Z: a positive bias moves fragments nearer.
    f32 depth_bias_constant = 0.0F;
    f32 depth_bias_slope = 0.0F;
};

/// Check `layout` supplies every input `reflection` reads, in its format. Needs no GPU.
[[nodiscard]] Result<void> check_vertex_layout(const ShaderReflection& reflection,
                                               const VertexLayout& layout);

/// A pipeline, its layout and its descriptor set layouts. Move-only; destroys them all.
class GraphicsPipeline {
public:
    [[nodiscard]] static Result<GraphicsPipeline> create(const Device& device,
                                                         const GraphicsPipelineDesc& desc);

    GraphicsPipeline() = default;
    ~GraphicsPipeline();
    GraphicsPipeline(const GraphicsPipeline&) = delete;
    GraphicsPipeline& operator=(const GraphicsPipeline&) = delete;
    GraphicsPipeline(GraphicsPipeline&& other) noexcept;
    GraphicsPipeline& operator=(GraphicsPipeline&& other) noexcept;

    [[nodiscard]] VkPipeline handle() const noexcept { return pipeline_; }
    [[nodiscard]] VkPipelineLayout layout() const noexcept { return layout_; }
    [[nodiscard]] std::span<const VkDescriptorSetLayout> set_layouts() const noexcept {
        return set_layouts_;
    }
    /// The merged push-constant block (size 0 if none).
    [[nodiscard]] const PushConstantBlock& push_constants() const noexcept {
        return push_constants_;
    }
    [[nodiscard]] explicit operator bool() const noexcept { return pipeline_ != VK_NULL_HANDLE; }

    /// Push `size` bytes of constants to every stage that reads them. Asserts the size
    /// matches the shaders' block.
    void push(VkCommandBuffer cmd, const void* data, u32 size) const;
    /// Bind `set` as descriptor set `index`, if the shaders use that set (they may not:
    /// an entry point that never reads the set's bindings has none).
    void bind_set(VkCommandBuffer cmd, u32 index, VkDescriptorSet set) const;

private:
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSetLayout> set_layouts_{};
    PushConstantBlock push_constants_{};
};

struct ComputePipelineDesc {
    std::string_view name;
    ShaderStage stage;
};

/// A compute pipeline, its layout and its descriptor set layouts. Move-only; destroys them.
/// Buffers are reached through device addresses in the push constants, as everywhere;
/// descriptor sets are for images.
class ComputePipeline {
public:
    [[nodiscard]] static Result<ComputePipeline> create(const Device& device,
                                                        const ComputePipelineDesc& desc);

    ComputePipeline() = default;
    ~ComputePipeline();
    ComputePipeline(const ComputePipeline&) = delete;
    ComputePipeline& operator=(const ComputePipeline&) = delete;
    ComputePipeline(ComputePipeline&& other) noexcept;
    ComputePipeline& operator=(ComputePipeline&& other) noexcept;

    [[nodiscard]] VkPipeline handle() const noexcept { return pipeline_; }
    [[nodiscard]] const PushConstantBlock& push_constants() const noexcept {
        return push_constants_;
    }
    [[nodiscard]] explicit operator bool() const noexcept { return pipeline_ != VK_NULL_HANDLE; }

    [[nodiscard]] std::span<const VkDescriptorSetLayout> set_layouts() const noexcept {
        return set_layouts_;
    }
    /// Bind `set` as descriptor set `index`, if the shader uses that set. Before dispatch().
    void bind_set(VkCommandBuffer cmd, u32 index, VkDescriptorSet set) const;
    /// Bind it, push `size` bytes of constants (asserted to match the shader's block) and
    /// run `groups` workgroups in a row, `rows` times, and that `layers` times.
    void dispatch(VkCommandBuffer cmd, const void* constants, u32 size, u32 groups, u32 rows = 1,
                  u32 layers = 1) const;

private:
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSetLayout> set_layouts_{};
    PushConstantBlock push_constants_{};
};

/// Merge the layouts several stages declare: bindings by (set, binding), push
/// constants into one block. Fails if two stages disagree. Needs no GPU.
[[nodiscard]] Result<ShaderReflection> merge_layouts(std::span<const ShaderStage> stages);

} // namespace plato::rhi
