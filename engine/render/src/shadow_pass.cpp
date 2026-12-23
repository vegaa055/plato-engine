#include "shadow_pass.hpp"

#include <plato/core/profile.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <cstddef>
#include <span>

#include "rendering.hpp"

namespace plato::render {

Result<ShadowPass> ShadowPass::create(const rhi::Device& device, ShaderLibrary& shaders,
                                      u32 map_size) {
    // mesh.slang's vs_shadow, depth only. Casters are drawn both ways round (open and
    // thin meshes cast too); a slope-scaled bias pushes their depth away from the sun
    // (negative: reverse-Z), against shadow acne on steep surfaces.
    auto pipeline = ShaderPipeline::create(
        device, shaders,
        {.shader = "mesh",
         .name = "Shadow casters",
         .push_constant_size = sizeof(DrawConstants),
         .vertex_stride = sizeof(Vertex),
         // vs_shadow reads the position only (the pipeline checks it is enough).
         .vertex_attributes = {{.location = 0,
                                .format = VK_FORMAT_R32G32B32_SFLOAT,
                                .offset = offsetof(Vertex, position)}},
         .depth_test = true,
         .depth_write = true,
         .cull_mode = VK_CULL_MODE_NONE,
         .vertex_entry = "vs_shadow",
         .fragment_entry = "",
         .depth_only = true,
         .depth_bias_slope = -1.5F},
        VK_FORMAT_UNDEFINED, format);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    ShadowPass pass(std::move(*pipeline));

    const u32 size = std::max(map_size, 1U);
    auto map = rhi::Image::create(
        device, {.name = "Shadow map",
                 .extent = {.width = size, .height = size},
                 .format = format,
                 .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                 .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                 .layers = max_cascades});
    if (!map) {
        return std::unexpected(map.error());
    }
    pass.map_ = std::move(*map);
    // Past the map's edge everything is lit: depth 0 is the far side of every cascade.
    auto sampler =
        rhi::Sampler::create(device, {.name = "Shadow map",
                                      .filter = VK_FILTER_LINEAR,
                                      .address = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
                                      .compare = true,
                                      .border = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK});
    if (!sampler) {
        return std::unexpected(sampler.error());
    }
    pass.sampler_ = std::move(*sampler);

    // mesh.slang: binding 0 of set 0, the cascades as an array, read by the fragment
    // shaders.
    const VkDescriptorSetLayoutBinding binding{.binding = 0,
                                               .descriptorType =
                                                   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               .descriptorCount = 1,
                                               .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                               .pImmutableSamplers = nullptr};
    auto layout =
        rhi::DescriptorSetLayout::create(device, "Shadow map set", std::span(&binding, 1));
    if (!layout) {
        return std::unexpected(layout.error());
    }
    pass.set_layout_ = std::move(*layout);
    const VkDescriptorPoolSize pool_size{.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                         .descriptorCount = 1};
    auto pool = rhi::DescriptorPool::create(device, "Shadow map sets", 1, std::span(&pool_size, 1));
    if (!pool) {
        return std::unexpected(pool.error());
    }
    pass.pool_ = std::move(*pool);
    auto set = pass.pool_.allocate(pass.set_layout_, "Shadow map");
    if (!set) {
        return std::unexpected(set.error());
    }
    pass.set_ = *set;
    rhi::write_image(device, pass.set_, 0, pass.map_.view(), pass.sampler_.handle(),
                     VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
    return pass;
}

GraphImage ShadowPass::add_to(RenderGraph& graph, const CascadeSet& cascades,
                              const MeshPass& meshes, const MeshStore& store, u32& drawn) {
    const GraphImage map = graph.import_image("Shadow map", map_, map_state_);
    graph.add_pass("Shadows")
        .uses(map, Use::DepthAttachment, Before::Discard)
        .record([this, &cascades, &meshes, &store, &drawn](const PassContext& pass) {
            PLATO_PROFILE_ZONE("ShadowPass");
            drawn = 0;
            const u32 count = std::min(cascades.count, max_cascades);
            for (u32 c = 0; c < count; ++c) {
                // Cleared to the far side (0), then the casters that reach this cascade.
                begin_rendering(pass.cmd, map_.extent(), VK_NULL_HANDLE, map_.layer_view(c),
                                VK_ATTACHMENT_LOAD_OP_CLEAR);
                drawn += meshes.record_casters(pass.cmd, pipeline_.pipeline(), store, c,
                                               cascades.cascades[c]);
                vkCmdEndRendering(pass.cmd);
            }
        });
    return map;
}

} // namespace plato::render
