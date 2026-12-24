// TerrainPass: draws a FrameView's terrain (shaders/terrain.slang) after the sky and before
// the meshes. TerrainStore: the patches' vertices on the GPU. Internal to plato::render.
//
// Every patch has the same number of vertices, so they live in slots of large buffers
// (pages), and a planet is one instanced draw: the vertex shader finds each instance's
// vertices through its patch's pointer.
#pragma once

#include <plato/core/containers/slot_map.hpp>
#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/render/renderer.hpp>
#include <plato/render/terrain.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/upload.hpp>

#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "mesh_pass.hpp"
#include "shader_pipeline.hpp"

namespace plato::render {

class SpaceData;

class TerrainStore {
public:
    static constexpr u32 page_patches = 256;
    static constexpr u64 patch_bytes =
        u64{geometry::patch_vertices} * sizeof(geometry::TerrainVertex);

    [[nodiscard]] Result<TerrainPatchHandle>
    create(const rhi::Device& device, rhi::StagingUploader& uploader,
           std::span<const geometry::TerrainVertex> vertices);
    /// Its slot is used again once the GPU's timeline has passed `safe_after`.
    void destroy(TerrainPatchHandle patch, rhi::DeletionQueue& deletions, u64 safe_after);
    [[nodiscard]] bool contains(TerrainPatchHandle patch) const noexcept {
        return patches_.contains(patch);
    }
    /// Where its vertices are, to a shader; 0 if it does not exist.
    [[nodiscard]] VkDeviceAddress address(TerrainPatchHandle patch) const noexcept;
    [[nodiscard]] usize size() const noexcept { return patches_.size(); }
    [[nodiscard]] u64 bytes() const noexcept { return pages_.size() * page_patches * patch_bytes; }
    void clear() noexcept;

private:
    std::vector<rhi::Buffer> pages_;
    /// Shared with the deletion queue, which may outlast a moved-from store.
    std::shared_ptr<std::vector<u32>> free_ = std::make_shared<std::vector<u32>>();
    SlotMap<u32, TerrainPatchTag> patches_; ///< each one's slot
};

/// Mirrors TerrainPatch in terrain.slang.
struct GpuTerrainPatch {
    VkDeviceAddress vertices = 0;
    f32 morph_start = 0.0F;
    f32 morph_scale = 0.0F;
    u32 coarser = 0;
    u32 finer = 0;
    u32 level = 0;
    u32 reserved = 0;
};
static_assert(sizeof(GpuTerrainPatch) == 32);

/// Mirrors Terrain in terrain.slang.
struct GpuTerrain {
    mat4 clip_from_world{1.0F};
    vec4 axis_x{0.0F};
    vec4 axis_y{0.0F};
    vec4 axis_z{0.0F};
    vec4 centre{0.0F};
    vec4 camera_low{0.0F};
    ivec4 camera{0};
    vec4 steep_color{0.0F};
    vec4 steep{0.0F};
    VkDeviceAddress patches = 0;
    VkDeviceAddress frame = 0;
    ivec4 reserved{0};
};
static_assert(sizeof(GpuTerrain) == 224);

/// The push constants (8 bytes, checked through reflection).
struct TerrainConstants {
    VkDeviceAddress terrain = 0;
};
static_assert(sizeof(TerrainConstants) == 8);

/// `terrain` as `camera` sees it, minus its pointers.
[[nodiscard]] GpuTerrain make_terrain(const TerrainView& terrain, const Camera& camera,
                                      const mat4& projection) noexcept;
[[nodiscard]] GpuTerrainPatch make_terrain_patch(const TerrainPatchView& patch,
                                                 VkDeviceAddress vertices) noexcept;

struct TerrainPassStats {
    u32 patches = 0;
    u64 triangles = 0;
};

class TerrainPass {
public:
    /// `uploader`: takes the triangles, the same for every patch.
    [[nodiscard]] static Result<TerrainPass> create(const rhi::Device& device,
                                                    ShaderLibrary& shaders,
                                                    rhi::StagingUploader& uploader, VkFormat color,
                                                    VkFormat depth);

    /// Inside dynamic rendering with a depth attachment. Writes the frame's data into
    /// `frame_buffer` (grown if needed: the GPU must be done with it). The shader reads
    /// `lit` as descriptor set 0. `space`: prepared for this view.
    [[nodiscard]] Result<TerrainPassStats> record(VkCommandBuffer cmd, VkExtent2D extent,
                                                  const FrameView& view, const TerrainStore& store,
                                                  const FrameLight& light, VkDescriptorSet lit,
                                                  const SpaceData& space,
                                                  rhi::Buffer& frame_buffer);

    [[nodiscard]] std::vector<ShaderPipeline*> pipelines();

private:
    TerrainPass(const rhi::Device& device, ShaderLibrary& shaders, ShaderPipeline pipeline,
                rhi::Buffer indices) noexcept
        : device_(&device)
        , shaders_(&shaders)
        , pipeline_(std::move(pipeline))
        , indices_(std::move(indices)) {}

    const rhi::Device* device_;
    ShaderLibrary* shaders_;
    ShaderPipeline pipeline_;
    std::optional<ShaderPipeline> rays_; ///< the same with rays, made when first needed
    rhi::Buffer indices_;
};

} // namespace plato::render
