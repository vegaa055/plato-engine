// NebulaVolumes: each nebula of a view as a volume of light and thickness, which the GPU works
// out when its definition is first seen (nebula_bake.slang) and which is kept while it is
// used. Internal to plato::render.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/render/nebula.hpp>
#include <plato/render/space.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/descriptors.hpp>

#include <array>
#include <list>
#include <vector>

#include "render_graph.hpp"
#include "shader_pipeline.hpp"

namespace plato::render {

/// Mirrors GpuNebula in nebula_bake.slang.
struct GpuNebula {
    vec4 shape{0.0F};
    vec4 dust{0.0F};
    vec4 gas{0.0F};
    vec4 hot{0.0F};
    vec4 offset{0.0F};
    std::array<vec4, NebulaDef::max_stars> star{};
    std::array<vec4, NebulaDef::max_stars> star_color{};
};
static_assert(sizeof(GpuNebula) == 336);
[[nodiscard]] GpuNebula make_nebula(const NebulaDef& def, u32 texels) noexcept;

class NebulaVolumes {
public:
    /// Texels across each volume: 2 million of them, 16 MiB.
    static constexpr u32 texels = 128;

    [[nodiscard]] static Result<NebulaVolumes> create(const rhi::Device& device,
                                                      ShaderLibrary& shaders);

    /// Every frame, before add_to: lets go of what is no longer needed.
    void begin_frame(rhi::DeletionQueue& deletions, u64 in_use_until);

    /// The volumes of the view's nebulae in this frame's graph, in their order, those that have
    /// to be made made first. One that fails is left out (logged).
    struct Drawn {
        const NebulaView* view = nullptr;
        GraphImage volume;
    };
    [[nodiscard]] std::vector<Drawn> add_to(RenderGraph& graph, std::span<const NebulaView> views,
                                            const dvec3& eye);

    [[nodiscard]] std::array<ComputeShader*, 2> shaders() noexcept { return {&matter_, &light_}; }
    /// How many have been made so far.
    [[nodiscard]] u32 made() const noexcept { return made_; }
    void clear() noexcept { kept_.clear(); }

private:
    struct Kept {
        NebulaDef def;
        rhi::Buffer constants;
        rhi::Image matter;
        AccessState matter_state;
        rhi::Image volume;
        AccessState volume_state;
        VkPipeline made_with = VK_NULL_HANDLE; ///< cs_light's; null: not made yet
        u64 last_used = 0;
    };

    NebulaVolumes(const rhi::Device& device, ComputeShader matter, ComputeShader light,
                  rhi::Sampler sampler) noexcept
        : device_(&device)
        , matter_(std::move(matter))
        , light_(std::move(light))
        , sampler_(std::move(sampler)) {}

    [[nodiscard]] Result<Kept*> keep(const NebulaDef& def);
    void add_bake(RenderGraph& graph, Kept& kept, GraphImage volume);

    const rhi::Device* device_;
    ComputeShader matter_;
    ComputeShader light_;
    rhi::Sampler sampler_;
    std::list<Kept> kept_; ///< a list: the graph's passes point at them
    u64 frame_ = 0;
    u32 made_ = 0;
};

} // namespace plato::render
