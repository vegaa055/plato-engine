#include <plato/core/assert.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/pipeline.hpp>
#include <plato/rhi/texture_table.hpp>

#include <algorithm>
#include <format>
#include <map>
#include <string>
#include <utility>

namespace plato::rhi {
namespace {

VkPipelineColorBlendAttachmentState blend_state(BlendMode mode) noexcept {
    VkPipelineColorBlendAttachmentState state{};
    state.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    switch (mode) {
    case BlendMode::Opaque: break;
    case BlendMode::Keep: state.colorWriteMask = 0; break;
    case BlendMode::Alpha:
        state.blendEnable = VK_TRUE;
        state.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        state.colorBlendOp = VK_BLEND_OP_ADD;
        state.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        state.alphaBlendOp = VK_BLEND_OP_ADD;
        break;
    case BlendMode::Additive:
        state.blendEnable = VK_TRUE;
        state.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        state.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
        state.colorBlendOp = VK_BLEND_OP_ADD;
        state.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        state.alphaBlendOp = VK_BLEND_OP_ADD;
        break;
    case BlendMode::Filter:
        state.blendEnable = VK_TRUE;
        state.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
        state.dstColorBlendFactor = VK_BLEND_FACTOR_SRC1_COLOR;
        state.colorBlendOp = VK_BLEND_OP_ADD;
        state.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        state.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        state.alphaBlendOp = VK_BLEND_OP_ADD;
        break;
    }
    return state;
}

} // namespace

Result<void> check_vertex_layout(const ShaderReflection& reflection, const VertexLayout& layout) {
    for (const VertexInput& input : reflection.vertex_inputs) {
        const auto supplied =
            std::ranges::find(layout.attributes, input.location, &VertexAttribute::location);
        if (supplied == layout.attributes.end()) {
            return fail(ErrorCode::InvalidData,
                        "the vertex shader reads '{}' at location {}, which the vertex layout "
                        "does not supply",
                        input.name, input.location);
        }
        if (supplied->format != input.format) {
            return fail(ErrorCode::InvalidData,
                        "vertex input '{}' (location {}) is {} in the shader but {} in the "
                        "vertex layout",
                        input.name, input.location, to_string(input.format),
                        to_string(supplied->format));
        }
        if (supplied->offset >= layout.stride) {
            return fail(ErrorCode::InvalidData,
                        "vertex attribute {} starts past the {}-byte stride", input.location,
                        layout.stride);
        }
    }
    return {};
}

Result<ShaderReflection> merge_layouts(std::span<const ShaderStage> stages) {
    ShaderReflection merged;
    for (const ShaderStage& stage : stages) {
        if (stage.module == nullptr || !*stage.module) {
            return fail(ErrorCode::InvalidArgument, "pipeline stage has no shader module");
        }
        const ShaderReflection& reflection = stage.module->reflection();
        const ShaderEntryPoint* entry = reflection.find_entry_point(stage.entry_point);
        if (entry == nullptr) {
            return fail(ErrorCode::NotFound, "shader '{}' has no entry point '{}'",
                        stage.module->name(), stage.entry_point);
        }
        if (merged.find_entry_point(entry->stage) != nullptr) {
            return fail(ErrorCode::InvalidArgument, "two {} stages in one pipeline",
                        to_string(entry->stage));
        }
        merged.entry_points.push_back(*entry);

        // Only what this entry point uses: one module may hold several entry points.
        const PushConstantBlock& pc = reflection.push_constants;
        if (pc.size > 0 && (pc.stages & stage_flags(entry->stage)) != 0) {
            if (merged.push_constants.size == 0) {
                merged.push_constants = pc;
                merged.push_constants.stages = 0;
            } else if (merged.push_constants.size != pc.size) {
                return fail(ErrorCode::InvalidData,
                            "stages disagree on the push-constant block size ({} vs {} bytes)",
                            merged.push_constants.size, pc.size);
            }
            merged.push_constants.stages |= stage_flags(entry->stage);
        }

        for (const DescriptorBinding& binding : reflection.bindings) {
            if ((binding.stages & stage_flags(entry->stage)) == 0) {
                continue;
            }
            auto existing = std::ranges::find_if(merged.bindings, [&](const DescriptorBinding& b) {
                return b.set == binding.set && b.binding == binding.binding;
            });
            if (existing == merged.bindings.end()) {
                DescriptorBinding copy = binding;
                copy.stages = stage_flags(entry->stage);
                merged.bindings.push_back(std::move(copy));
            } else if (existing->type != binding.type || existing->count != binding.count) {
                return fail(ErrorCode::InvalidData,
                            "stages disagree on set {} binding {} ('{}' vs '{}')", binding.set,
                            binding.binding, existing->name, binding.name);
            } else {
                existing->stages |= stage_flags(entry->stage);
            }
        }

        if (entry->stage == VK_SHADER_STAGE_VERTEX_BIT) {
            merged.vertex_inputs = entry->vertex_inputs; // this entry point's, not the module's
        }
    }
    std::ranges::sort(merged.bindings, [](const DescriptorBinding& a, const DescriptorBinding& b) {
        return std::pair(a.set, a.binding) < std::pair(b.set, b.binding);
    });
    return merged;
}

namespace {

/// The descriptor set layouts and the pipeline layout that `reflection` asks for.
Result<void> create_layouts(const Device& device, std::string_view name,
                            const ShaderReflection& reflection,
                            std::vector<VkDescriptorSetLayout>& set_layouts,
                            VkPipelineLayout& pipeline_layout) {
    const VkDevice vk = device.device();
    // Descriptor set layouts, one per set number from 0 to the highest used (Vulkan
    // needs every set below the highest, even if empty).
    std::map<u32, std::vector<VkDescriptorSetLayoutBinding>> sets;
    for (const DescriptorBinding& binding : reflection.bindings) {
        sets[binding.set].push_back({.binding = binding.binding,
                                     .descriptorType = binding.type,
                                     .descriptorCount = binding.count,
                                     .stageFlags = binding.stages,
                                     .pImmutableSamplers = nullptr});
    }
    const u32 set_count = sets.empty() ? 0 : sets.rbegin()->first + 1;
    for (u32 set = 0; set < set_count; ++set) {
        const std::vector<VkDescriptorSetLayoutBinding>& bindings = sets[set];
        if (std::ranges::any_of(bindings, [](const VkDescriptorSetLayoutBinding& binding) {
                return binding.descriptorCount == 0;
            })) {
            // An array without a size: the texture table.
            for (const VkDescriptorSetLayoutBinding& binding : bindings) {
                const bool fits =
                    binding.binding == 0
                        ? binding.descriptorCount == 0 &&
                              binding.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
                        : binding.binding == 1 &&
                              binding.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER;
                if (!fits) {
                    return fail(ErrorCode::InvalidData,
                                "set {} has an array without a size, but is not the texture table "
                                "(textures at binding 0, a sampler at 1)",
                                set);
                }
            }
            auto table = TextureTable::create_layout(device);
            if (!table) {
                return std::unexpected(table.error());
            }
            set_layouts.push_back(table->release());
            continue;
        }
        VkDescriptorSetLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.bindingCount = static_cast<u32>(bindings.size());
        info.pBindings = bindings.data();
        VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
        if (const VkResult r = vkCreateDescriptorSetLayout(vk, &info, nullptr, &set_layout);
            r != VK_SUCCESS) {
            return vk_fail("vkCreateDescriptorSetLayout", r);
        }
        set_layouts.push_back(set_layout);
        device.set_debug_name(set_layout, std::format("{} set {}", name, set));
    }

    VkPushConstantRange range{};
    range.stageFlags = reflection.push_constants.stages;
    range.offset = 0;
    range.size = reflection.push_constants.size;

    VkPipelineLayoutCreateInfo layout_info{};
    layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout_info.setLayoutCount = static_cast<u32>(set_layouts.size());
    layout_info.pSetLayouts = set_layouts.data();
    layout_info.pushConstantRangeCount = range.size > 0 ? 1 : 0;
    layout_info.pPushConstantRanges = &range;
    if (const VkResult r = vkCreatePipelineLayout(vk, &layout_info, nullptr, &pipeline_layout);
        r != VK_SUCCESS) {
        return vk_fail("vkCreatePipelineLayout", r);
    }
    device.set_debug_name(pipeline_layout, std::format("{} layout", name));
    return {};
}

} // namespace

Result<GraphicsPipeline> GraphicsPipeline::create(const Device& device,
                                                  const GraphicsPipelineDesc& desc) {
    auto layout = merge_layouts(desc.stages);
    if (!layout) {
        return fail(layout.error().code, "pipeline '{}': {}", desc.name, layout.error().message);
    }
    if (auto checked = check_vertex_layout(*layout, desc.vertex_layout); !checked) {
        return fail(checked.error().code, "pipeline '{}': {}", desc.name, checked.error().message);
    }

    const VkDevice vk = device.device();
    GraphicsPipeline pipeline;
    pipeline.device_ = vk;
    pipeline.push_constants_ = layout->push_constants;

    if (auto made =
            create_layouts(device, desc.name, *layout, pipeline.set_layouts_, pipeline.layout_);
        !made) {
        return std::unexpected(made.error());
    }

    // Fixed-function state.
    std::vector<VkPipelineShaderStageCreateInfo> stage_infos;
    std::vector<std::string> entry_names; // null-terminated copies for Vulkan
    entry_names.reserve(desc.stages.size());
    for (const ShaderStage& stage : desc.stages) {
        entry_names.emplace_back(stage.entry_point);
    }
    for (usize i = 0; i < desc.stages.size(); ++i) {
        VkPipelineShaderStageCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        info.stage = layout->entry_points[i].stage;
        info.module = desc.stages[i].module->handle();
        info.pName = entry_names[i].c_str();
        stage_infos.push_back(info);
    }

    const VkVertexInputBindingDescription vertex_binding{.binding = 0,
                                                         .stride = desc.vertex_layout.stride,
                                                         .inputRate = VK_VERTEX_INPUT_RATE_VERTEX};
    std::vector<VkVertexInputAttributeDescription> vertex_attributes;
    for (const VertexAttribute& attribute : desc.vertex_layout.attributes) {
        vertex_attributes.push_back({.location = attribute.location,
                                     .binding = 0,
                                     .format = attribute.format,
                                     .offset = attribute.offset});
    }
    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    if (desc.vertex_layout.stride > 0) {
        vertex_input.vertexBindingDescriptionCount = 1;
        vertex_input.pVertexBindingDescriptions = &vertex_binding;
        vertex_input.vertexAttributeDescriptionCount = static_cast<u32>(vertex_attributes.size());
        vertex_input.pVertexAttributeDescriptions = vertex_attributes.data();
    }

    VkPipelineInputAssemblyStateCreateInfo input_assembly{};
    input_assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    input_assembly.topology = desc.topology;

    VkPipelineViewportStateCreateInfo viewport{};
    viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = desc.cull_mode;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth = 1.0F;
    if (desc.depth_bias_constant != 0.0F || desc.depth_bias_slope != 0.0F) {
        raster.depthBiasEnable = VK_TRUE;
        raster.depthBiasConstantFactor = desc.depth_bias_constant;
        raster.depthBiasSlopeFactor = desc.depth_bias_slope;
    }

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    if (desc.depth_format != VK_FORMAT_UNDEFINED && desc.depth_test) {
        depth.depthTestEnable = VK_TRUE;
        depth.depthWriteEnable = desc.depth_write ? VK_TRUE : VK_FALSE;
        depth.depthCompareOp = desc.depth_compare;
    }

    const std::vector<VkPipelineColorBlendAttachmentState> attachments(desc.color_formats.size(),
                                                                       blend_state(desc.blend));
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = static_cast<u32>(attachments.size());
    blend.pAttachments = attachments.data();

    const VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{};
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;

    VkPipelineRenderingCreateInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering.colorAttachmentCount = static_cast<u32>(desc.color_formats.size());
    rendering.pColorAttachmentFormats = desc.color_formats.data();
    rendering.depthAttachmentFormat = desc.depth_format;

    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.pNext = &rendering;
    info.stageCount = static_cast<u32>(stage_infos.size());
    info.pStages = stage_infos.data();
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &input_assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blend;
    info.pDynamicState = &dynamic;
    info.layout = pipeline.layout_;
    if (const VkResult r =
            vkCreateGraphicsPipelines(vk, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline.pipeline_);
        r != VK_SUCCESS) {
        return vk_fail("vkCreateGraphicsPipelines", r);
    }
    device.set_debug_name(pipeline.pipeline_, desc.name);
    return pipeline;
}

GraphicsPipeline::~GraphicsPipeline() {
    destroy();
}

GraphicsPipeline::GraphicsPipeline(GraphicsPipeline&& other) noexcept
    : device_(std::exchange(other.device_, VK_NULL_HANDLE))
    , pipeline_(std::exchange(other.pipeline_, VK_NULL_HANDLE))
    , layout_(std::exchange(other.layout_, VK_NULL_HANDLE))
    , set_layouts_(std::exchange(other.set_layouts_, {}))
    , push_constants_(std::move(other.push_constants_)) {}

GraphicsPipeline& GraphicsPipeline::operator=(GraphicsPipeline&& other) noexcept {
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        pipeline_ = std::exchange(other.pipeline_, VK_NULL_HANDLE);
        layout_ = std::exchange(other.layout_, VK_NULL_HANDLE);
        set_layouts_ = std::exchange(other.set_layouts_, {});
        push_constants_ = std::move(other.push_constants_);
    }
    return *this;
}

void GraphicsPipeline::destroy() noexcept {
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    if (pipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(device_, pipeline_, nullptr);
    }
    if (layout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device_, layout_, nullptr);
    }
    for (const VkDescriptorSetLayout set_layout : set_layouts_) {
        vkDestroyDescriptorSetLayout(device_, set_layout, nullptr);
    }
    pipeline_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
    set_layouts_.clear();
    device_ = VK_NULL_HANDLE;
}

void GraphicsPipeline::push(VkCommandBuffer cmd, const void* data, u32 size) const {
    PLATO_ASSERT(size == push_constants_.size, "push-constant size mismatch");
    if (size > 0) {
        vkCmdPushConstants(cmd, layout_, push_constants_.stages, 0, size, data);
    }
}

void GraphicsPipeline::bind_set(VkCommandBuffer cmd, u32 index, VkDescriptorSet set) const {
    if (index < set_layouts_.size()) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, index, 1, &set, 0,
                                nullptr);
    }
}

Result<ComputePipeline> ComputePipeline::create(const Device& device,
                                                const ComputePipelineDesc& desc) {
    auto layout = merge_layouts({&desc.stage, 1});
    if (!layout) {
        return fail(layout.error().code, "pipeline '{}': {}", desc.name, layout.error().message);
    }
    if (layout->entry_points.front().stage != VK_SHADER_STAGE_COMPUTE_BIT) {
        return fail(ErrorCode::InvalidArgument, "pipeline '{}': '{}' is a {} entry point",
                    desc.name, desc.stage.entry_point,
                    to_string(layout->entry_points.front().stage));
    }
    const VkDevice vk = device.device();
    ComputePipeline pipeline;
    pipeline.device_ = vk;
    pipeline.push_constants_ = layout->push_constants;

    if (auto made =
            create_layouts(device, desc.name, *layout, pipeline.set_layouts_, pipeline.layout_);
        !made) {
        return std::unexpected(made.error());
    }

    const std::string entry(desc.stage.entry_point); // null-terminated
    VkComputePipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = desc.stage.module->handle();
    info.stage.pName = entry.c_str();
    info.layout = pipeline.layout_;
    if (const VkResult r =
            vkCreateComputePipelines(vk, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline.pipeline_);
        r != VK_SUCCESS) {
        return vk_fail("vkCreateComputePipelines", r);
    }
    device.set_debug_name(pipeline.pipeline_, desc.name);
    return pipeline;
}

ComputePipeline::~ComputePipeline() {
    destroy();
}

ComputePipeline::ComputePipeline(ComputePipeline&& other) noexcept
    : device_(std::exchange(other.device_, VK_NULL_HANDLE))
    , pipeline_(std::exchange(other.pipeline_, VK_NULL_HANDLE))
    , layout_(std::exchange(other.layout_, VK_NULL_HANDLE))
    , set_layouts_(std::exchange(other.set_layouts_, {}))
    , push_constants_(std::move(other.push_constants_)) {}

ComputePipeline& ComputePipeline::operator=(ComputePipeline&& other) noexcept {
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        pipeline_ = std::exchange(other.pipeline_, VK_NULL_HANDLE);
        layout_ = std::exchange(other.layout_, VK_NULL_HANDLE);
        set_layouts_ = std::exchange(other.set_layouts_, {});
        push_constants_ = std::move(other.push_constants_);
    }
    return *this;
}

void ComputePipeline::destroy() noexcept {
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    if (pipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(device_, pipeline_, nullptr);
    }
    if (layout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device_, layout_, nullptr);
    }
    for (const VkDescriptorSetLayout set_layout : set_layouts_) {
        vkDestroyDescriptorSetLayout(device_, set_layout, nullptr);
    }
    set_layouts_.clear();
    pipeline_ = VK_NULL_HANDLE;
    layout_ = VK_NULL_HANDLE;
    device_ = VK_NULL_HANDLE;
}

void ComputePipeline::bind_set(VkCommandBuffer cmd, u32 index, VkDescriptorSet set) const {
    if (index < set_layouts_.size()) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, index, 1, &set, 0,
                                nullptr);
    }
}

void ComputePipeline::dispatch(VkCommandBuffer cmd, const void* constants, u32 size, u32 groups,
                               u32 rows, u32 layers) const {
    PLATO_ASSERT(size == push_constants_.size, "push-constant size mismatch");
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
    if (size > 0) {
        vkCmdPushConstants(cmd, layout_, push_constants_.stages, 0, size, constants);
    }
    vkCmdDispatch(cmd, groups, rows, layers);
}

} // namespace plato::rhi
