#include <plato/core/assert.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/pipeline.hpp>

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
    }
    return state;
}

} // namespace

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
            merged.vertex_inputs = reflection.vertex_inputs;
        }
    }
    std::ranges::sort(merged.bindings, [](const DescriptorBinding& a, const DescriptorBinding& b) {
        return std::pair(a.set, a.binding) < std::pair(b.set, b.binding);
    });
    return merged;
}

Result<GraphicsPipeline> GraphicsPipeline::create(const Device& device,
                                                  const GraphicsPipelineDesc& desc) {
    auto layout = merge_layouts(desc.stages);
    if (!layout) {
        return fail(layout.error().code, "pipeline '{}': {}", desc.name, layout.error().message);
    }
    if (!layout->vertex_inputs.empty()) {
        return fail(ErrorCode::Unsupported,
                    "pipeline '{}': the vertex shader reads vertex attributes ('{}' at location "
                    "{}), which need vertex buffers (Phase 1.4)",
                    desc.name, layout->vertex_inputs.front().name,
                    layout->vertex_inputs.front().location);
    }

    const VkDevice vk = device.device();
    GraphicsPipeline pipeline;
    pipeline.device_ = vk;
    pipeline.push_constants_ = layout->push_constants;

    // Descriptor set layouts, one per set number from 0 to the highest used (Vulkan
    // needs every set below the highest, even if empty).
    std::map<u32, std::vector<VkDescriptorSetLayoutBinding>> sets;
    for (const DescriptorBinding& binding : layout->bindings) {
        sets[binding.set].push_back({.binding = binding.binding,
                                     .descriptorType = binding.type,
                                     .descriptorCount = binding.count,
                                     .stageFlags = binding.stages,
                                     .pImmutableSamplers = nullptr});
    }
    const u32 set_count = sets.empty() ? 0 : sets.rbegin()->first + 1;
    for (u32 set = 0; set < set_count; ++set) {
        const std::vector<VkDescriptorSetLayoutBinding>& bindings = sets[set];
        VkDescriptorSetLayoutCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        info.bindingCount = static_cast<u32>(bindings.size());
        info.pBindings = bindings.data();
        VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
        if (const VkResult r = vkCreateDescriptorSetLayout(vk, &info, nullptr, &set_layout);
            r != VK_SUCCESS) {
            return vk_fail("vkCreateDescriptorSetLayout", r);
        }
        pipeline.set_layouts_.push_back(set_layout);
        device.set_debug_name(set_layout, std::format("{} set {}", desc.name, set));
    }

    VkPushConstantRange range{};
    range.stageFlags = layout->push_constants.stages;
    range.offset = 0;
    range.size = layout->push_constants.size;

    VkPipelineLayoutCreateInfo layout_info{};
    layout_info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layout_info.setLayoutCount = static_cast<u32>(pipeline.set_layouts_.size());
    layout_info.pSetLayouts = pipeline.set_layouts_.data();
    layout_info.pushConstantRangeCount = range.size > 0 ? 1 : 0;
    layout_info.pPushConstantRanges = &range;
    if (const VkResult r = vkCreatePipelineLayout(vk, &layout_info, nullptr, &pipeline.layout_);
        r != VK_SUCCESS) {
        return vk_fail("vkCreatePipelineLayout", r);
    }
    device.set_debug_name(pipeline.layout_, std::format("{} layout", desc.name));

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

    VkPipelineVertexInputStateCreateInfo vertex_input{};
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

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

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depth{};
    depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;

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

} // namespace plato::rhi
