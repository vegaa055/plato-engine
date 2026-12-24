// ShadowPass: the sun's cascaded shadow map. Internal to plato::render.
//
// One depth image with a layer per cascade (shadow_cascades.hpp fits them), drawn each
// frame before the scene from the mesh pass's shadow casters (those of their meshlets that
// reach a cascade: cull_pass.hpp), then read by the
// lit shaders through a comparison sampler (LitSet).
// With shadows off its pass draws nothing, and the map is still ready for reading, so the
// mesh shaders' binding is always valid.
#pragma once

#include <plato/core/result.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/descriptors.hpp>

#include "cull_pass.hpp"
#include "lit_set.hpp"
#include "mesh_pass.hpp"
#include "render_graph.hpp"
#include "shader_pipeline.hpp"
#include "shadow_cascades.hpp"

namespace plato::render {

class OctreePass;

class ShadowPass {
public:
    static constexpr VkFormat format = VK_FORMAT_D32_SFLOAT;

    /// `map_size` texels square per cascade (at least 1; 1 is for no shadows).
    [[nodiscard]] static Result<ShadowPass> create(const rhi::Device& device,
                                                   ShaderLibrary& shaders, u32 map_size);

    /// The pass that draws `cascades`, after CullPass::add_first (`culling` null: there is
    /// no mesh to draw), and that of `octrees` that cast shadows. Passes that draw meshes are to
    /// use the map it returns (FragmentSampled). What it is given must last until the graph has
    /// executed.
    [[nodiscard]] GraphImage add_to(RenderGraph& graph, const CascadeSet& cascades,
                                    const MeshPass& meshes, const CullPass* culling,
                                    const rhi::BufferHeap& heap, const SkinPass* skins,
                                    const OctreePass* octrees = nullptr);

    /// The map and its comparison sampler.
    [[nodiscard]] SampledImage map() const noexcept { return {map_.view(), sampler_.handle()}; }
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
};

} // namespace plato::render
