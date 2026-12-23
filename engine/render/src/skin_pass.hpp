// SkinPass: puts the vertices of meshes with joints where those have them (shaders/skin.slang),
// each frame before culling. MeshPass::prepare says which, and gives the instances it does so
// for a mesh record of their own, so nothing after this knows that they move (ADR 0044).
#pragma once

#include <plato/core/result.hpp>
#include <plato/rhi/buffer.hpp>

#include <array>
#include <vector>

#include "render_graph.hpp"
#include "shader_pipeline.hpp"

namespace plato::rhi {
class DeletionQueue;
}

namespace plato::render {

/// Mirrors SkinConstants in skin.slang.
struct SkinConstants {
    VkDeviceAddress vertices = 0;
    VkDeviceAddress skin = 0;
    VkDeviceAddress joints = 0; ///< GpuJoint
    VkDeviceAddress moved = 0;
    VkDeviceAddress meshlets = 0;
    VkDeviceAddress moved_meshlets = 0;
    VkDeviceAddress indices = 0;
    u32 vertex_count = 0;
    u32 meshlet_count = 0;
};
static_assert(sizeof(SkinConstants) == 64);

/// Mirrors Joint in skin.slang: the rows of a 3x4.
struct GpuJoint {
    std::array<vec4, 3> rows{};
};
static_assert(sizeof(GpuJoint) == 48);
[[nodiscard]] GpuJoint make_joint(const mat4& matrix) noexcept;

class SkinPass {
public:
    /// The most vertices a mesh with joints may have: those of the most groups in a row.
    static constexpr u32 most_vertices = 65535 * 64;

    [[nodiscard]] static Result<SkinPass> create(const rhi::Device& device, ShaderLibrary& shaders);

    /// Before MeshPass::prepare: nothing to move yet.
    void begin(rhi::DeletionQueue& deletions, u64 in_use_until) noexcept;
    /// Room for `size` bytes of what is moved this frame: where it is. Once a frame.
    [[nodiscard]] Result<VkDeviceAddress> reserve(u64 size);
    void add(const SkinConstants& job) { jobs_.push_back(job); }
    [[nodiscard]] usize jobs() const noexcept { return jobs_.size(); }

    /// The pass, if there is anything to move.
    void add_to(RenderGraph& graph);
    /// Tells the graph how `pass` reads what was moved.
    void read_by(RenderPass& pass, Use use) const;

    /// For hot reload.
    [[nodiscard]] std::array<ComputeShader*, 2> shaders() noexcept {
        return {&vertices_, &meshlets_};
    }

private:
    SkinPass(const rhi::Device& device, ComputeShader vertices, ComputeShader meshlets) noexcept
        : device_(&device)
        , vertices_(std::move(vertices))
        , meshlets_(std::move(meshlets)) {}

    const rhi::Device* device_;
    ComputeShader vertices_;
    ComputeShader meshlets_;
    rhi::Buffer moved_; ///< shared by the frames in flight, as they run in order
    AccessState state_;
    GraphBuffer graph_;
    std::vector<SkinConstants> jobs_;
    rhi::DeletionQueue* deletions_ = nullptr;
    u64 in_use_until_ = 0;
};

} // namespace plato::render
