// MeshPass: draws MeshInstances (shaders/mesh.slang) with depth testing.
#pragma once

#include <plato/core/containers/slot_map.hpp>
#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/render/mesh.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/buffer.hpp>

#include <string>

#include "shader_pipeline.hpp"

namespace plato::render {

/// A mesh's GPU copy.
struct GpuMesh {
    rhi::Buffer vertices;
    rhi::Buffer indices;
    u32 index_count = 0;
    std::string name;
};

using MeshStore = SlotMap<GpuMesh, MeshTag>;

/// Mirrors MeshConstants in mesh.slang (128 bytes, checked through reflection).
struct MeshConstants {
    mat4 clip_from_object;
    vec4 normal_x; ///< World-space normal matrix columns (xyz).
    vec4 normal_y;
    vec4 normal_z;
    vec4 tint;
};
static_assert(sizeof(MeshConstants) == 128);

/// The constants for one instance. The camera's position is subtracted in double
/// precision (to_camera_relative) before anything becomes float.
[[nodiscard]] MeshConstants make_mesh_constants(const MeshInstance& instance, const Camera& camera,
                                                const mat4& projection) noexcept;

struct MeshPassStats {
    u32 draws = 0;
    u64 triangles = 0;
};

class MeshPass {
public:
    [[nodiscard]] static Result<MeshPass> create(const rhi::Device& device, ShaderLibrary& shaders,
                                                 VkFormat color, VkFormat depth);

    /// Inside dynamic rendering with a depth attachment. Instances whose mesh is gone
    /// are skipped.
    MeshPassStats record(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view,
                         const MeshStore& meshes) const;

    [[nodiscard]] ShaderPipeline& pipeline() noexcept { return pipeline_; }

private:
    explicit MeshPass(ShaderPipeline pipeline) noexcept
        : pipeline_(std::move(pipeline)) {}

    ShaderPipeline pipeline_;
};

} // namespace plato::render
