// MeshPass: draws MeshInstances (shaders/mesh.slang) by material, with depth testing.
//
// All meshes are in one heap (rhi::BufferHeap), split into meshlets, and shaders reach their
// vertices by address: nothing is bound for a mesh, so one command draws any number of them
// (ADR 0042). Each frame, prepare() writes one buffer for the frame (lights and shadow
// cascades, the material table, every instance's transform, material and mesh, and which
// meshlets there are to draw) into the frame slot's upload buffer. The GPU decides from that
// which meshlets are drawn (cull_pass.hpp), and record() and record_casters() have it draw
// them: one indirect command for each pipeline and page of the heap.
//
// Draws are sorted by pipeline (opaque first, then additive), then mesh. A material's
// pipeline is chosen by its MaterialKey; pipelines are built when a material first needs one
// (ensure_pipeline).
#pragma once

#include <plato/core/containers/slot_map.hpp>
#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/geometry/meshlets.hpp>
#include <plato/render/material.hpp>
#include <plato/render/mesh.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/buffer_heap.hpp>

#include <map>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "cull_pass.hpp"
#include "shader_pipeline.hpp"
#include "shadow_cascades.hpp"
#include "skin_pass.hpp"

namespace plato::render {

/// Mirrors MeshRecord in geometry.slang.
struct GpuMeshRecord {
    VkDeviceAddress vertices = 0; ///< geometry::Vertex
    VkDeviceAddress meshlets = 0; ///< GpuMeshlet
};
static_assert(sizeof(GpuMeshRecord) == 16);

/// Mirrors Meshlet in geometry.slang.
struct GpuMeshlet {
    vec4 sphere{0.0F};   ///< middle, radius
    vec4 cone{0.0F};     ///< axis, cutoff
    u32 first_index = 0; ///< in the page's index buffer
    u32 index_count = 0;
    u32 reserved[2] = {};
};
static_assert(sizeof(GpuMeshlet) == 48);

/// A mesh's GPU copy: its vertices, meshlets and indices, in one piece of the heap.
struct GpuMesh {
    rhi::BufferRange range;
    GpuMeshRecord record;
    std::vector<geometry::MeshLevel> levels; ///< the finest first; their indices do not count
    f32 radius = 0.0F;                       ///< round its origin
    std::string name;
    // For one that joints move:
    VkDeviceAddress skin = 0;    ///< geometry::SkinVertex; 0: nothing moves it
    VkDeviceAddress indices = 0; ///< the page's index buffer
    u32 joints = 0;              ///< how many it needs
    // For rays:
    u32 vertices = 0;
    VkDeviceAddress triangles = 0; ///< the indices of its finest level
    u32 triangle_count = 0;
    f32 bulge = 0.0F; ///< see bulge_of()
};

/// The same, not on the GPU yet: what goes into the heap.
struct PackedMesh {
    static constexpr u64 alignment = 16;
    std::vector<std::byte> bytes;
    u64 meshlets = 0; ///< where they begin
    u64 skin = 0;     ///< where that begins, if the mesh has one
};
/// `offset`: of the mesh in its page, bytes: a multiple of `alignment`. `meshlets`: of `mesh`.
[[nodiscard]] PackedMesh pack_mesh(const MeshData& mesh,
                                   std::span<const geometry::Meshlet> meshlets, u64 offset);
/// The size of that.
[[nodiscard]] u64 packed_size(const MeshData& mesh, usize meshlets) noexcept;

/// What a mesh in the heap at `range` is, `packed` as pack_mesh() did it.
[[nodiscard]] GpuMesh describe_mesh(const MeshData& mesh, const geometry::MeshDetail& detail,
                                    const rhi::BufferRange& range, const PackedMesh& packed,
                                    std::string_view name);

/// How far the smooth surface that some of `mesh`'s triangles stand for is outside of them at
/// most, going by their corners' normals; 0 if it is faceted. Rays that leave along the surface
/// must start as far out as that, or the triangles next to them are in their way.
[[nodiscard]] f32 bulge_of(const MeshData& mesh, std::span<const u32> triangles) noexcept;

using MeshStore = SlotMap<GpuMesh, MeshTag>;

/// Which of a mesh's levels to draw when it is `distance` away from its middle: the coarsest that
/// is off by at most `pixels`. `focal`: how many pixels something one metre large, one metre
/// ahead takes up; `scale`: the instance's largest.
[[nodiscard]] u32 level_for(const GpuMesh& mesh, f32 distance, f32 scale, f32 focal,
                            f32 pixels) noexcept;

/// A texture's GPU copy, and its number in the table.
struct GpuTexture {
    rhi::Image image;
    u32 number = 0;
    u64 bytes = 0;
    std::string name;
};
using TextureStore = SlotMap<GpuTexture, TextureTag>;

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
    vec4 sky_light{0.0F};      ///< rgb: the deep-space colour's light, a: scale of the baked sky's
    VkDeviceAddress space = 0; ///< SpaceData::space()
    u32 in_space = 0;          ///< whether there is one
    u32 reserved = 0;
    VkDeviceAddress rays = 0; ///< GpuRays (ray_scene.hpp); 0: none are traced
    uvec2 reserved2{0};
};
static_assert(sizeof(GpuFrame) == 544);

inline constexpr u32 no_texture = 0xFFFFFFFFU;
struct GpuMaterial {
    vec4 base_color;
    vec4 emissive;
    vec4 params; ///< roughness, metallic, specular, shininess
    /// Numbers in the texture table: base colour, normal, surface, emissive.
    std::array<u32, 4> textures{no_texture, no_texture, no_texture, no_texture};
    vec4 mapping{1.0F, 1.0F, 1.0F, 0.0F}; ///< uv scale, normal strength, ShadingModel
};
static_assert(sizeof(GpuMaterial) == 80);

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
    u32 mesh = 0;     ///< index into the frame's GpuMeshRecords
    f32 bulge = 0.0F; ///< GpuMesh::bulge, metres
    u32 reserved = 0;
};
static_assert(sizeof(GpuInstance) == 128);

/// The push constants (40 bytes, checked through reflection).
struct DrawConstants {
    VkDeviceAddress frame = 0;
    VkDeviceAddress instances = 0;
    VkDeviceAddress materials = 0;
    VkDeviceAddress meshes = 0;
    u32 cascade = 0; ///< vs_shadow: the cascade drawn into
    u32 reserved = 0;
};
static_assert(sizeof(DrawConstants) == 40);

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
    GpuMaterial gpu; ///< without its textures' numbers: those are looked up every frame
    MaterialTextures textures;
    MaterialKey key;
    std::string name;
};

using MaterialStore = SlotMap<GpuMaterialEntry, MaterialTag>;

/// A validated definition as the GPU sees it.
[[nodiscard]] Result<GpuMaterialEntry> make_material(const MaterialDef& def, std::string_view name,
                                                     const MaterialTextures& textures = {});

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

/// What everything that is lit in a frame is lit by: of all of the above, and `space`
/// (SpaceData's) and `rays` (RayScene's), 0 if there are none.
struct FrameLight {
    const CascadeSet& cascades;
    u32 shadow_map_size = 0;
    VkDeviceAddress space = 0;
    VkDeviceAddress rays = 0;
};
[[nodiscard]] GpuFrame make_frame(const FrameView& view, VkExtent2D extent,
                                  const FrameLight& light) noexcept;

/// One instance to draw, in the order of the draws.
struct DrawItem {
    u32 pipeline = 0; ///< MaterialKey::packed of the pipeline used
    u32 mesh = 0;     ///< the mesh handle's index
    u32 source = 0;   ///< index into FrameView::meshes
    u32 page = 0;     ///< of the heap, that the mesh is in
};

/// Of a DrawItem: whether what it draws is not opaque.
[[nodiscard]] constexpr bool is_blended(u32 pipeline) noexcept {
    return pipeline >= static_cast<u32>(MaterialBlend::Additive) << 8U;
}

/// Sorts draws by pipeline, then page, then mesh (then their order in the view, so the result
/// is deterministic).
void sort_draws(std::vector<DrawItem>& draws);

/// What one indirect command draws: a GpuCullBatch.
struct DrawBatch {
    u32 pipeline = 0; ///< MaterialKey::packed
    u32 page = 0;
    u32 first_group = 0;
    u32 groups = 0;
};

/// Meshlets for the GPU to choose from, in the order in which they are to be drawn. Pure.
class MeshletList {
public:
    void clear();
    /// The next instance's, for a draw with this pipeline from this page: `meshlets` of its
    /// mesh's from `first_meshlet` on. A batch is of one pipeline and page, and of whole groups.
    void add(u32 pipeline, u32 page, u32 instance, u32 meshlets, bool both_sides,
             u32 first_meshlet = 0);

    [[nodiscard]] std::span<const DrawBatch> batches() const noexcept { return batches_; }
    [[nodiscard]] const std::vector<GpuMeshletRun>& runs() const noexcept { return runs_; }
    [[nodiscard]] const std::vector<GpuCullGroup>& groups() const noexcept { return groups_; }
    [[nodiscard]] u32 meshlets() const noexcept { return meshlets_; }

private:
    std::vector<DrawBatch> batches_;
    std::vector<GpuMeshletRun> runs_;
    std::vector<GpuCullGroup> groups_;
    u32 slots_ = 0;
    u32 meshlets_ = 0;
};

/// What instances and materials name.
struct MeshAssets {
    const MeshStore& meshes;
    const MaterialStore& materials;
    const TextureStore& textures;
    MaterialHandle default_material;
    SkinPass* skins = nullptr; ///< null: meshes with joints stay as they were modelled
};

/// Writes a GpuMaterial for each of them, in the store's order, with their textures' numbers.
void write_materials(const MeshAssets& assets, std::byte* to);

/// The descriptor sets meshes are drawn with: LitSet's, and the texture table's. Null if no
/// material's shader reads it.
struct MeshSets {
    VkDescriptorSet lit = VK_NULL_HANDLE;
    VkDescriptorSet textures = VK_NULL_HANDLE;
};

class MeshPass {
public:
    [[nodiscard]] static Result<MeshPass> create(const rhi::Device& device, ShaderLibrary& shaders,
                                                 VkFormat color, VkFormat depth);

    /// Builds the pipeline for `key` if there is none yet. On failure, draws with the
    /// key fall back to the default material's pipeline.
    Result<> ensure_pipeline(const MaterialKey& key, VkFormat color, VkFormat depth);

    /// Writes the frame's data into `frame_buffer` (grown if needed: the GPU must be done
    /// with it) and lists the draws; records nothing. Instances whose mesh is gone are
    /// skipped; a missing material means the default one. What joints move is left for the
    /// SkinPass to do. `views`: CullPass::begin's. With rays, the pipelines that trace them are
    /// built when they are first needed.
    [[nodiscard]] Result<> prepare(VkExtent2D extent, const FrameView& view,
                                   const MeshAssets& assets, const FrameLight& light,
                                   const CullViews& views, rhi::Buffer& frame_buffer);
    /// What prepare() listed; nothing if it failed.
    [[nodiscard]] const CullInput& to_cull() const noexcept { return to_cull_; }
    [[nodiscard]] std::span<const DrawBatch> opaque() const noexcept { return opaque_.batches(); }
    [[nodiscard]] std::span<const DrawBatch> blended() const noexcept { return blended_.batches(); }
    [[nodiscard]] u32 instances() const noexcept { return static_cast<u32>(items_.size()); }
    /// Of the instances; the casters' are not counted again.
    [[nodiscard]] u32 meshlets() const noexcept { return opaque_.meshlets() + blended_.meshlets(); }

    /// For RayScene: the instances, and where an item's GpuInstance is and its vertices are.
    [[nodiscard]] std::span<const DrawItem> items() const noexcept { return items_; }
    [[nodiscard]] VkDeviceAddress instance(usize item) const noexcept {
        return constants_.instances + item * sizeof(GpuInstance);
    }
    [[nodiscard]] VkDeviceAddress vertices(usize item) const noexcept {
        return records_[record_of_[item]].vertices;
    }
    [[nodiscard]] VkDeviceAddress materials() const noexcept { return constants_.materials; }

    /// Of the instances: how many are drawn in less than full detail.
    [[nodiscard]] u32 coarser() const noexcept { return coarser_; }

    /// Inside dynamic rendering with a depth attachment: opaque() or blended(), as the GPU
    /// wrote them at `written`. Returns the pipelines bound. Those that trace rays are drawn
    /// twice, first only their depth: a pixel that something nearer covers later would cost as
    /// much as one that is seen.
    u32 record(VkCommandBuffer cmd, std::span<const DrawBatch> batches,
               const IndirectDraws& written, const rhi::BufferHeap& heap,
               const MeshSets& sets) const;
    /// Inside dynamic rendering into cascade `index`'s layer of the shadow map: the shadow
    /// casters (opaque, casting), with `depth_only` (mesh.slang's vs_shadow).
    void record_casters(VkCommandBuffer cmd, const rhi::GraphicsPipeline& depth_only, u32 index,
                        const IndirectDraws& written, const rhi::BufferHeap& heap) const;

    /// Every pipeline, for hot reload and format changes.
    [[nodiscard]] std::vector<ShaderPipeline*> pipelines();
    [[nodiscard]] usize pipeline_count() const noexcept { return pipelines_.size(); }

private:
    MeshPass(const rhi::Device& device, ShaderLibrary& shaders) noexcept
        : device_(&device)
        , shaders_(&shaders) {}

    /// Added to MaterialKey::packed for the pipeline that traces rays.
    static constexpr u32 with_rays = 1U << 4U;
    /// And, if opaque, to that for the one that writes only depth, before it.
    static constexpr u32 depth_first = 1U << 5U;
    /// Those with rays, like their twin without. False, and that one is used, if it cannot be.
    bool ensure_ray_pipeline(u32 key);

    u32 record_as(VkCommandBuffer cmd, std::span<const DrawBatch> batches,
                  const IndirectDraws& written, const rhi::BufferHeap& heap, const MeshSets& sets,
                  bool only_depth) const;

    const rhi::Device* device_;
    ShaderLibrary* shaders_;
    std::map<u32, ShaderPipeline> pipelines_; ///< by MaterialKey::packed
    std::set<u32> refused_;                   ///< with rays: not to be tried again
    // Reused each frame.
    std::vector<DrawItem> items_;
    std::vector<GpuMeshRecord> records_;
    std::vector<u32> record_of_; ///< for each item
    std::vector<GpuJoint> joints_;
    std::vector<SkinConstants> moving_;
    u32 coarser_ = 0;
    MeshletList opaque_;
    MeshletList blended_;
    MeshletList casters_;
    CullInput to_cull_;
    DrawConstants constants_{}; ///< pointers into this frame's buffer
};

} // namespace plato::render
