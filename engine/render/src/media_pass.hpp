// MediaPass: draws what lies between things (ADR 0043), over the scene and as far as its depth
// goes: air and rings (air.slang), nebulae (nebula.slang), engines' plumes (plume.slang).
// Internal to plato::render.
//
// Each planet's air and rings, and each nebula, is a pass over the part of the picture it
// covers, the furthest first: it adds light, and dims what is behind it colour by colour
// (rhi::BlendMode::Filter). They are taken to be apart from each other; a planet inside a
// nebula is drawn over all of it. Plumes, which only add light, come last.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/descriptors.hpp>

#include <array>
#include <optional>

#include "nebula_volume.hpp"
#include "render_graph.hpp"
#include "shader_pipeline.hpp"
#include "space_data.hpp"

namespace plato::render {

/// Mirrors GpuEye in lib/media.slang.
struct GpuEye {
    vec4 right{0.0F};
    vec4 up{0.0F};
    vec4 forward{0.0F};
};
/// `camera` for a picture of `extent`.
[[nodiscard]] GpuEye make_eye(const Camera& camera, VkExtent2D extent) noexcept;

/// Mirrors AirConstants in air.slang.
struct AirConstants {
    GpuEye eye;
    vec4 sun_color{0.0F};
    VkDeviceAddress space = 0;
    u32 atmosphere = 0;
    u32 rings = 0;
};
static_assert(sizeof(AirConstants) == 80);

/// Mirrors NebulaConstants in nebula.slang.
struct NebulaConstants {
    GpuEye eye;
    vec4 position{0.0F};
};
static_assert(sizeof(NebulaConstants) == 64);
[[nodiscard]] NebulaConstants make_nebula_constants(const NebulaView& nebula, const Camera& camera,
                                                    VkExtent2D extent) noexcept;

/// Mirrors PlumeConstants in plume.slang.
struct PlumeConstants {
    mat4 clip_from_world{1.0F};
    VkDeviceAddress plumes = 0;
    f32 nearest = 0.0F;
    u32 reserved = 0;
};
static_assert(sizeof(PlumeConstants) == 80);

/// The part of the picture that a ball may cover; nothing if it is out of view.
[[nodiscard]] std::optional<VkRect2D> covered_by(const dvec3& centre, f64 radius,
                                                 const Camera& camera, VkExtent2D extent) noexcept;

class MediaPass {
public:
    [[nodiscard]] static Result<MediaPass> create(const rhi::Device& device, ShaderLibrary& shaders,
                                                  VkFormat color);

    /// Every frame, before add_to.
    void begin_frame(rhi::DeletionQueue& deletions, u64 in_use_until) {
        nebulae_.begin_frame(deletions, in_use_until);
    }

    /// Adds what the view has of it; false if there is none. `space` must be prepared for the
    /// view, and last with it until the graph has executed.
    bool add_to(RenderGraph& graph, GraphImage light, GraphImage depth, const FrameView& view,
                VkExtent2D extent, const SpaceData& space);

    [[nodiscard]] std::array<ShaderPipeline*, 3> pipelines() noexcept {
        return {&air_, &nebula_, &plume_};
    }
    [[nodiscard]] std::array<ComputeShader*, 2> shaders() noexcept { return nebulae_.shaders(); }
    void clear() noexcept { nebulae_.clear(); }

private:
    MediaPass(const rhi::Device& device, ShaderPipeline air, ShaderPipeline nebula,
              ShaderPipeline plume, NebulaVolumes nebulae, rhi::Sampler sampler) noexcept
        : device_(&device)
        , air_(std::move(air))
        , nebula_(std::move(nebula))
        , plume_(std::move(plume))
        , nebulae_(std::move(nebulae))
        , sampler_(std::move(sampler)) {}

    /// The scene's depth, and a volume if there is one, as the pipeline's set 0.
    [[nodiscard]] bool bind(const PassContext& pass, const rhi::GraphicsPipeline& pipeline,
                            GraphImage depth, std::optional<GraphImage> volume) const;

    const rhi::Device* device_;
    ShaderPipeline air_;
    ShaderPipeline nebula_;
    ShaderPipeline plume_;
    NebulaVolumes nebulae_;
    rhi::Sampler sampler_;
};

} // namespace plato::render
