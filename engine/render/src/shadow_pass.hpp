// ShadowPass: the sun's cascaded shadow map. Internal to plato::render.
//
// One depth image with a layer per cascade (shadow_cascades.hpp fits them), drawn each
// frame before the scene from the mesh pass's prepared shadow casters, then read by the
// mesh shaders through a comparison sampler (descriptor set 0; ShadowPass owns the set).
// With shadows off its pass draws nothing, and the map is still ready for reading, so the
// mesh shaders' binding is always valid.
#pragma once

#include <plato/core/result.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/descriptors.hpp>

#include "mesh_pass.hpp"
#include "render_graph.hpp"
#include "shader_pipeline.hpp"
#include "shadow_cascades.hpp"

namespace plato::render {

class ShadowPass {
public:
    static constexpr VkFormat format = VK_FORMAT_D32_SFLOAT;

    /// `map_size` texels square per cascade (at least 1; 1 is for no shadows).
    [[nodiscard]] static Result<ShadowPass> create(const rhi::Device& device,
                                                   ShaderLibrary& shaders, u32 map_size);

    /// The pass that draws `cascades`, after MeshPass::prepare. Passes that draw meshes are
    /// to use the map it returns (FragmentSampled). `drawn` is set to the draws made. What it
    /// is given must last until the graph has executed.
    [[nodiscard]] GraphImage add_to(RenderGraph& graph, const CascadeSet& cascades,
                                    const MeshPass& meshes, const MeshStore& store, u32& drawn);

    /// Set 0 of the mesh pipelines: the map and its comparison sampler.
    [[nodiscard]] VkDescriptorSet set() const noexcept { return set_; }
    [[nodiscard]] u32 map_size() const noexcept { return map_.extent().width; }
    /// Depth only, fixed format.
    [[nodiscard]] ShaderPipeline& pipeline() noexcept { return pipeline_; }

private:
    explicit ShadowPass(ShaderPipeline pipeline) noexcept
        : pipeline_(std::move(pipeline)) {}

    ShaderPipeline pipeline_;
    rhi::Image map_;
    AccessState map_state_;
    rhi::Sampler sampler_;
    rhi::DescriptorSetLayout set_layout_;
    rhi::DescriptorPool pool_;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
};

} // namespace plato::render
