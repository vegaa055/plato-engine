// OctreePass: draws voxels in octrees (shaders/voxels.slang, ADR 0045): into the scene, and into
// the sun's shadow cascades. Internal to plato::render.
//
// The nodes are in the heap that meshes are in. prepare() writes what a frame's instances are
// into the frame slot's buffer; they are then one instanced draw of boxes.
#pragma once

#include <plato/core/containers/slot_map.hpp>
#include <plato/core/result.hpp>
#include <plato/render/octree.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/buffer_heap.hpp>

#include <optional>
#include <string>
#include <vector>

#include "mesh_pass.hpp"
#include "shader_pipeline.hpp"

namespace plato::render {

/// An octree's GPU copy: its nodes, in one piece of the heap.
struct GpuOctree {
    rhi::BufferRange range;
    u32 levels = 0;
    std::string name;
};
using OctreeStore = SlotMap<GpuOctree, OctreeTag>;

/// Mirrors OctreeInstance in voxels.slang.
struct GpuOctreeInstance {
    VkDeviceAddress nodes = 0;
    u32 levels = 0;
    f32 voxels_per_metre = 0.0F;
    vec4 eye{0.0F};
    GpuInstance instance;
};
static_assert(sizeof(GpuOctreeInstance) == 160);
/// Without its nodes and material.
[[nodiscard]] GpuOctreeInstance make_octree_instance(const OctreeInstance& instance, u32 levels,
                                                     const Camera& camera) noexcept;

/// The push constants (40 bytes, checked through reflection).
struct OctreeConstants {
    VkDeviceAddress frame = 0;
    VkDeviceAddress octrees = 0;
    VkDeviceAddress materials = 0;
    u32 cascade = 0;
    f32 pixel = 0.0F;
    f32 reach = 0.0F;
    u32 reserved = 0;
};
static_assert(sizeof(OctreeConstants) == 40);

class OctreePass {
public:
    [[nodiscard]] static Result<OctreePass> create(const rhi::Device& device,
                                                   ShaderLibrary& shaders, VkFormat color,
                                                   VkFormat depth, VkFormat shadow_depth);

    /// Writes the view's octrees into `frame_buffer` (grown if needed: the GPU must be done with
    /// it). `frame`: what the meshes are drawn with this frame (make_frame and so on).
    [[nodiscard]] Result<> prepare(VkExtent2D extent, const FrameView& view,
                                   const OctreeStore& octrees, const MeshAssets& assets,
                                   const GpuFrame& frame, rhi::Buffer& frame_buffer);
    /// None if it failed.
    [[nodiscard]] std::span<const GpuOctreeInstance> instances() const noexcept {
        return instances_;
    }
    [[nodiscard]] bool casts(usize instance) const noexcept { return instance < casters_; }
    /// Where the GpuInstance of an instance is, and the GpuMaterials.
    [[nodiscard]] VkDeviceAddress instance(usize index) const noexcept;
    [[nodiscard]] VkDeviceAddress materials() const noexcept { return constants_.materials; }

    /// Inside dynamic rendering with a depth attachment.
    void record(VkCommandBuffer cmd, const MeshSets& sets) const;
    /// Inside dynamic rendering into cascade `index`'s layer of the shadow map.
    void record_casters(VkCommandBuffer cmd, u32 index) const;

    [[nodiscard]] std::vector<ShaderPipeline*> pipelines();

private:
    OctreePass(const rhi::Device& device, ShaderLibrary& shaders, ShaderPipeline scene,
               ShaderPipeline shadow) noexcept
        : device_(&device)
        , shaders_(&shaders)
        , scene_(std::move(scene))
        , shadow_(std::move(shadow)) {}

    const rhi::Device* device_;
    ShaderLibrary* shaders_;
    ShaderPipeline scene_;
    ShaderPipeline shadow_;
    std::optional<ShaderPipeline> rays_;       ///< the scene's with rays, made when first needed
    std::vector<GpuOctreeInstance> instances_; ///< those that cast shadows first
    u32 casters_ = 0;
    bool with_rays_ = false;
    OctreeConstants constants_;
};

} // namespace plato::render
