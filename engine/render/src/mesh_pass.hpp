// MeshPass: draws MeshInstances (shaders/mesh.slang) by material, with depth testing.
//
// Each frame, record() writes one buffer for the frame (lights, the material table, every
// instance's transform and material) into the frame slot's upload buffer, and each draw
// pushes 32 bytes: three pointers into that buffer and its instance's index. Draws are
// sorted by pipeline (opaque first, then additive), then mesh, so each pipeline and
// mesh is bound once. A material's pipeline is chosen by its MaterialKey; pipelines are
// built when a material first needs one (ensure_pipeline).
#pragma once

#include <plato/core/containers/slot_map.hpp>
#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/render/material.hpp>
#include <plato/render/mesh.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/buffer.hpp>

#include <map>
#include <string>
#include <vector>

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

// --- Data the shaders read (mesh.slang); every member 16-byte aligned, so C++ and
// --- Slang lay them out the same.

struct GpuFrame {
    vec4 sun_direction; ///< xyz: towards the sun, unit
    vec4 sun_color;
    vec4 fill_color;
    vec4 ambient;
};
static_assert(sizeof(GpuFrame) == 64);

struct GpuMaterial {
    vec4 base_color;
    vec4 emissive;
    vec4 params; ///< roughness, metallic, specular, shininess
    vec4 reserved{0.0F};
};
static_assert(sizeof(GpuMaterial) == 64);

struct GpuInstance {
    mat4 clip_from_object;
    vec4 world_x; ///< Rows of the camera-relative world-from-object 3x4.
    vec4 world_y;
    vec4 world_z;
    vec4 normal_x; ///< World-space normal matrix columns (xyz).
    vec4 normal_y;
    vec4 normal_z;
    vec4 tint;
    u32 material = 0;
    u32 reserved[3] = {};
};
static_assert(sizeof(GpuInstance) == 192);

/// The push constants (32 bytes, checked through reflection).
struct DrawConstants {
    VkDeviceAddress frame = 0;
    VkDeviceAddress instances = 0;
    VkDeviceAddress materials = 0;
    u32 instance = 0;
    u32 reserved = 0;
};
static_assert(sizeof(DrawConstants) == 32);

/// What sets a material's pipeline apart.
struct MaterialKey {
    ShadingModel model = ShadingModel::Lambert;
    bool double_sided = false;
    MaterialBlend blend = MaterialBlend::Opaque;

    /// Sorts opaque before additive, then by model and sidedness.
    [[nodiscard]] constexpr u32 packed() const noexcept {
        return (static_cast<u32>(blend) << 8U) | (static_cast<u32>(model) << 1U) |
               (double_sided ? 1U : 0U);
    }
    auto operator<=>(const MaterialKey&) const = default;
};

/// A material: what the shaders read, and its pipeline's key.
struct GpuMaterialEntry {
    GpuMaterial gpu;
    MaterialKey key;
    std::string name;
};

using MaterialStore = SlotMap<GpuMaterialEntry, MaterialTag>;

/// A validated definition as the GPU sees it.
[[nodiscard]] Result<GpuMaterialEntry> make_material(const MaterialDef& def, std::string_view name);

/// One instance's GPU data, minus its material index. The camera's position is
/// subtracted in double precision (to_camera_relative) before anything becomes float.
[[nodiscard]] GpuInstance make_instance(const MeshInstance& instance, const Camera& camera,
                                        const mat4& projection) noexcept;

/// The lights as the shaders read them (direction normalized; a zero one points up).
[[nodiscard]] GpuFrame make_frame(const Lighting& lighting) noexcept;

struct MeshPassStats {
    u32 draws = 0;
    u64 triangles = 0;
    u32 pipeline_binds = 0;
};

/// One draw in the order the pass will record it.
struct DrawItem {
    u32 pipeline = 0; ///< MaterialKey::packed of the pipeline used
    u32 mesh = 0;     ///< the mesh handle's index
    u32 source = 0;   ///< index into FrameView::meshes
};

/// Sorts draws by pipeline, then mesh (then their order in the view, so the result is
/// deterministic).
void sort_draws(std::vector<DrawItem>& draws);

class MeshPass {
public:
    [[nodiscard]] static Result<MeshPass> create(const rhi::Device& device, ShaderLibrary& shaders,
                                                 VkFormat color, VkFormat depth);

    /// Builds the pipeline for `key` if there is none yet. On failure, draws with the
    /// key fall back to the default material's pipeline.
    Result<> ensure_pipeline(const MaterialKey& key, VkFormat color, VkFormat depth);

    /// Inside dynamic rendering with a depth attachment. Writes the frame's data into
    /// `frame_buffer` (grown if needed: the GPU must be done with it). Instances whose
    /// mesh is gone are skipped; a missing material means `default_material`.
    [[nodiscard]] Result<MeshPassStats> record(VkCommandBuffer cmd, VkExtent2D extent,
                                               const FrameView& view, const MeshStore& meshes,
                                               const MaterialStore& materials,
                                               MaterialHandle default_material,
                                               rhi::Buffer& frame_buffer);

    /// Every pipeline, for hot reload and format changes.
    [[nodiscard]] std::vector<ShaderPipeline*> pipelines();
    [[nodiscard]] usize pipeline_count() const noexcept { return pipelines_.size(); }

private:
    MeshPass(const rhi::Device& device, ShaderLibrary& shaders) noexcept
        : device_(&device)
        , shaders_(&shaders) {}

    const rhi::Device* device_;
    ShaderLibrary* shaders_;
    std::map<u32, ShaderPipeline> pipelines_; ///< by MaterialKey::packed
    std::vector<DrawItem> draws_;             ///< reused each frame
};

} // namespace plato::render
