#include "shadow_pass.hpp"

#include <plato/core/profile.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>

#include "octree_pass.hpp"
#include "rendering.hpp"

namespace plato::render {

Result<ShadowPass> ShadowPass::create(const rhi::Device& device, ShaderLibrary& shaders,
                                      u32 map_size) {
    // mesh.slang's vs_shadow, depth only. Casters are drawn both ways round (open and
    // thin meshes cast too); a slope-scaled bias pushes their depth away from the sun
    // (negative: reverse-Z), against shadow acne on steep surfaces.
    auto pipeline = ShaderPipeline::create(device, shaders,
                                           {.shader = "mesh",
                                            .name = "Shadow casters",
                                            .push_constant_size = sizeof(DrawConstants),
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
    return pass;
}

GraphImage ShadowPass::add_to(RenderGraph& graph, const CascadeSet& cascades,
                              const MeshPass& meshes, const CullPass* culling,
                              const rhi::BufferHeap& heap, const SkinPass* skins,
                              const OctreePass* octrees) {
    const GraphImage map = graph.import_image("Shadow map", map_, map_state_);
    RenderPass& shadows = graph.add_pass("Shadows");
    shadows.uses(map, Use::DepthAttachment, Before::Discard);
    if (culling != nullptr) {
        shadows.uses(culling->draws(), Use::IndirectRead);
        if (skins != nullptr) {
            skins->read_by(shadows, Use::VertexRead);
        }
    }
    shadows.record([this, &cascades, &meshes, culling, &heap, octrees](const PassContext& pass) {
        PLATO_PROFILE_ZONE("ShadowPass");
        const u32 count = std::min(cascades.count, max_cascades);
        for (u32 c = 0; c < count; ++c) {
            // Cleared to the far side (0), then the casters that reach this cascade.
            begin_rendering(pass.cmd, map_.extent(), VK_NULL_HANDLE, map_.layer_view(c),
                            VK_ATTACHMENT_LOAD_OP_CLEAR);
            if (culling != nullptr) {
                meshes.record_casters(pass.cmd, pipeline_.pipeline(), c, culling->cascade(c), heap);
            }
            if (octrees != nullptr) {
                octrees->record_casters(pass.cmd, c);
            }
            vkCmdEndRendering(pass.cmd);
        }
    });
    return map;
}

} // namespace plato::render
