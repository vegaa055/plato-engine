// MeshPass: draws MeshInstances (shaders/mesh.slang) by material, with depth testing.
//
// Each frame, prepare() writes one buffer for the frame (lights and shadow cascades, the
// material table, every instance's transform and material) into the frame slot's upload
// buffer and decides the draws. record() then draws them into the frame; each draw
// pushes 32 bytes: three pointers into that buffer and its instance's index. Before
// that, record_casters() draws the opaque ones into each shadow cascade. Draws are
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
#include "shadow_cascades.hpp"

namespace plato::render {

/// A mesh's GPU copy.
struct GpuMesh {
    rhi::Buffer vertices;
    rhi::Buffer indices;
    u32 index_count = 0;
    f32 radius = 0.0F; ///< bounding sphere around the mesh's origin, metres
    std::string name;
};

/// The bounding radius of `mesh`'s vertices around its origin.
[[nodiscard]] f32 bounding_radius(const MeshData& mesh) noexcept;

using MeshStore = SlotMap<GpuMesh, MeshTag>;

// --- Data the shaders read (mesh.slang); every member 16-byte aligned, so C++ and
// --- Slang lay them out the same.

struct GpuFrame {
    vec4 sun_direction; ///< xyz: towards the sun, unit
    vec4 sun_color;
    vec4 fill_color;
    vec4 ambient;
    mat4 cascades[max_cascades]{};      ///< camera-relative world -> cascade clip space
    vec4 cascade_texels{0.0F};          ///< metres per texel, per cascade
    vec4 cascade_depth_scale{0.0F};     ///< depth units per metre, per cascade
    vec4 shadow{0.0F};                  ///< cascade count (0: none), filter radius, bias, distance
    vec4 shadow2{0.0F};                 ///< 1 / map size, show cascades (1)
    mat4 clip_from_world{1.0F};         ///< projection * view rotation (camera-relative world)
    vec4 sky_x{1.0F, 0.0F, 0.0F, 0.0F}; ///< xyz: rows of the sky's axes from the world's
    vec4 sky_y{0.0F, 1.0F, 0.0F, 0.0F};
    vec4 sky_z{0.0F, 0.0F, 1.0F, 0.0F};
    vec4 sky_light{0.0F}; ///< rgb: the deep-space colour's light, a: scale of the baked sky's
};
static_assert(sizeof(GpuFrame) == 512);

struct GpuMaterial {
    vec4 base_color;
    vec4 emissive;
    vec4 params; ///< roughness, metallic, specular, shininess
    vec4 reserved{0.0F};
};
static_assert(sizeof(GpuMaterial) == 64);

struct GpuInstance {
    vec4 world_x; ///< Rows of the camera-relative world-from-object 3x4.
    vec4 world_y;
    vec4 world_z;
    /// World-space normal matrix columns (xyz), and in w what the position (the rows' w)
    /// lost when it was rounded to floats.
    vec4 normal_x;
    vec4 normal_y;
    vec4 normal_z;
    vec4 tint;
    u32 material = 0;
    u32 reserved[3] = {};
};
static_assert(sizeof(GpuInstance) == 128);

/// The push constants (32 bytes, checked through reflection).
struct DrawConstants {
    VkDeviceAddress frame = 0;
    VkDeviceAddress instances = 0;
    VkDeviceAddress materials = 0;
    u32 instance = 0;
    u32 cascade = 0; ///< vs_shadow: the cascade drawn into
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
[[nodiscard]] GpuInstance make_instance(const MeshInstance& instance,
                                        const Camera& camera) noexcept;

/// The lights and shadows as the shaders read them (direction normalized; a zero one
/// points up). `map_size`: the shadow map's, in texels.
[[nodiscard]] GpuFrame make_frame(const Lighting& lighting, const CascadeSet& cascades = {},
                                  u32 map_size = 0) noexcept;
/// Adds the light of the view's sky, turned as the view has it.
void set_sky_light(GpuFrame& frame, const FrameView& view) noexcept;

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

    /// Writes the frame's data into `frame_buffer` (grown if needed: the GPU must be done
    /// with it) and decides the draws; records nothing. Instances whose mesh is gone are
    /// skipped; a missing material means `default_material`.
    [[nodiscard]] Result<MeshPassStats>
    prepare(VkExtent2D extent, const FrameView& view, const MeshStore& meshes,
            const MaterialStore& materials, MaterialHandle default_material,
            const CascadeSet& cascades, u32 shadow_map_size, rhi::Buffer& frame_buffer);
    /// Inside dynamic rendering with a depth attachment: the prepared draws. `lit`: LitSet's.
    void record(VkCommandBuffer cmd, const MeshStore& meshes, VkDescriptorSet lit) const;
    /// Inside dynamic rendering into cascade `index`'s layer of the shadow map: the
    /// prepared shadow casters (opaque, casting) that reach it, with `depth_only`
    /// (mesh.slang's vs_shadow). Returns the draws made.
    u32 record_casters(VkCommandBuffer cmd, const rhi::GraphicsPipeline& depth_only,
                       const MeshStore& meshes, u32 index, const ShadowCascade& cascade) const;

    /// Every pipeline, for hot reload and format changes.
    [[nodiscard]] std::vector<ShaderPipeline*> pipelines();
    [[nodiscard]] usize pipeline_count() const noexcept { return pipelines_.size(); }

private:
    MeshPass(const rhi::Device& device, ShaderLibrary& shaders) noexcept
        : device_(&device)
        , shaders_(&shaders) {}

    const rhi::Device* device_;
    ShaderLibrary* shaders_;
    /// A prepared draw that casts shadows: its index and its bounding sphere.
    struct Caster {
        u32 draw = 0;
        vec3 centre{0.0F}; ///< camera-relative
        f32 radius = 0.0F;
    };

    std::map<u32, ShaderPipeline> pipelines_; ///< by MaterialKey::packed
    std::vector<DrawItem> draws_;             ///< reused each frame
    std::vector<MeshHandle> draw_meshes_;     ///< each draw's mesh, in draw order
    std::vector<Caster> casters_;
    DrawConstants constants_{}; ///< pointers into this frame's buffer
};

} // namespace plato::render
