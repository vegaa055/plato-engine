#include "octree_pass.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <utility>

namespace plato::render {

namespace {

/// A box as a strip of triangles.
constexpr u32 box_vertices = 14;

ShaderPipelineConfig scene_config(bool with_rays) {
    return {.shader = with_rays ? "voxels_rays" : "voxels",
            .name = with_rays ? "Octrees, rays" : "Octrees",
            .push_constant_size = sizeof(OctreeConstants),
            .depth_test = true,
            .depth_write = true,
            // The far sides: they are there from within the box, too.
            .cull_mode = VK_CULL_MODE_FRONT_BIT,
            .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP};
}

} // namespace

GpuOctreeInstance make_octree_instance(const OctreeInstance& instance, u32 levels,
                                       const Camera& camera) noexcept {
    const dvec3 scale = glm::abs(instance.scale);
    GpuOctreeInstance gpu{.nodes = 0,
                          .levels = levels,
                          .voxels_per_metre =
                              static_cast<f32>(1.0 / std::max({scale.x, scale.y, scale.z})),
                          .eye = vec4(vec3(glm::inverse(instance.orientation) *
                                           (camera.position - instance.position) / instance.scale),
                                      0.0F),
                          .instance = make_instance({.position = instance.position,
                                                     .orientation = instance.orientation,
                                                     .scale = instance.scale,
                                                     .tint = instance.tint},
                                                    camera)};
    return gpu;
}

Result<OctreePass> OctreePass::create(const rhi::Device& device, ShaderLibrary& shaders,
                                      VkFormat color, VkFormat depth, VkFormat shadow_depth) {
    auto scene = ShaderPipeline::create(device, shaders, scene_config(false), color, depth);
    if (!scene) {
        return std::unexpected(std::move(scene.error()));
    }
    auto shadow = ShaderPipeline::create(device, shaders,
                                         {.shader = "voxels",
                                          .name = "Octrees, shadows",
                                          .push_constant_size = sizeof(OctreeConstants),
                                          .depth_test = true,
                                          .depth_write = true,
                                          // The far sides, too: cascades are seen mirrored.
                                          .cull_mode = VK_CULL_MODE_BACK_BIT,
                                          .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
                                          .vertex_entry = "vs_shadow",
                                          .fragment_entry = "fs_shadow",
                                          .depth_only = true},
                                         VK_FORMAT_UNDEFINED, shadow_depth);
    if (!shadow) {
        return std::unexpected(std::move(shadow.error()));
    }
    return OctreePass(device, shaders, std::move(*scene), std::move(*shadow));
}

Result<> OctreePass::prepare(VkExtent2D extent, const FrameView& view, const OctreeStore& octrees,
                             const MeshAssets& assets, const GpuFrame& frame,
                             rhi::Buffer& frame_buffer) {
    instances_.clear();
    casters_ = 0;
    with_rays_ = frame.rays != 0;
    const MaterialStore& materials = assets.materials;
    const GpuMaterialEntry* fallback = materials.get(assets.default_material);
    f64 longest = 0.0;
    for (const bool casting : {true, false}) {
        for (const OctreeInstance& instance : view.octrees) {
            const GpuOctree* octree = octrees.get(instance.octree);
            if (octree == nullptr || instance.cast_shadows != casting ||
                instance.scale.x * instance.scale.y * instance.scale.z == 0.0) {
                continue;
            }
            const GpuMaterialEntry* material = materials.get(instance.material);
            material = material != nullptr ? material : fallback;
            if (material == nullptr) {
                continue;
            }
            GpuOctreeInstance gpu = make_octree_instance(instance, octree->levels, view.camera);
            gpu.nodes = octree->range.address;
            gpu.instance.material = static_cast<u32>(material - materials.values().data());
            instances_.push_back(gpu);
            longest = std::max(longest, glm::length(instance.scale) *
                                            static_cast<f64>(u32{1} << octree->levels));
        }
        if (casting) {
            casters_ = static_cast<u32>(instances_.size());
        }
    }
    if (instances_.empty()) {
        return {};
    }
    if (with_rays_ && !rays_) {
        auto made = ShaderPipeline::create(*device_, *shaders_, scene_config(true),
                                           scene_.color_format(), scene_.depth_format());
        if (!made) {
            instances_.clear();
            return std::unexpected(std::move(made.error()));
        }
        rays_.emplace(std::move(*made));
    }

    const u64 materials_at = sizeof(GpuFrame);
    const u64 octrees_at = materials_at + materials.size() * sizeof(GpuMaterial);
    const u64 size = octrees_at + instances_.size() * sizeof(GpuOctreeInstance);
    if (frame_buffer.size() < size) {
        auto grown =
            rhi::Buffer::create(*device_, {.name = "Octree frame data",
                                           .size = std::max<u64>(size + size / 2, 16 * 1024),
                                           .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = rhi::MemoryUsage::Dynamic});
        if (!grown) {
            instances_.clear();
            return std::unexpected(std::move(grown.error()));
        }
        frame_buffer = std::move(*grown);
    }
    std::byte* bytes = frame_buffer.mapped().data();
    const VkDeviceAddress base = frame_buffer.device_address();
    std::memcpy(bytes, &frame, sizeof(frame));
    write_materials(assets, bytes + materials_at);
    std::memcpy(bytes + octrees_at, instances_.data(),
                instances_.size() * sizeof(GpuOctreeInstance));
    constants_ = {.frame = base,
                  .octrees = base + octrees_at,
                  .materials = base + materials_at,
                  .cascade = 0,
                  .pixel = static_cast<f32>(2.0 * std::tan(view.camera.vertical_fov * 0.5) /
                                            static_cast<f64>(std::max(extent.height, 1U))) *
                           std::max(view.detail_pixels, 0.0F),
                  .reach = static_cast<f32>(longest * 1.01)};
    return {};
}

VkDeviceAddress OctreePass::instance(usize index) const noexcept {
    return constants_.octrees + index * sizeof(GpuOctreeInstance) +
           offsetof(GpuOctreeInstance, instance);
}

void OctreePass::record(VkCommandBuffer cmd, const MeshSets& sets) const {
    if (instances_.empty()) {
        return;
    }
    const rhi::GraphicsPipeline& pipeline = (with_rays_ ? *rays_ : scene_).pipeline();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    pipeline.bind_set(cmd, 0, sets.lit);
    pipeline.bind_set(cmd, 1, sets.textures);
    pipeline.push(cmd, &constants_, sizeof(constants_));
    vkCmdDraw(cmd, box_vertices, static_cast<u32>(instances_.size()), 0, 0);
}

void OctreePass::record_casters(VkCommandBuffer cmd, u32 index) const {
    if (casters_ == 0) {
        return;
    }
    OctreeConstants constants = constants_;
    constants.cascade = index;
    const rhi::GraphicsPipeline& pipeline = shadow_.pipeline();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    pipeline.push(cmd, &constants, sizeof(constants));
    vkCmdDraw(cmd, box_vertices, casters_, 0, 0);
}

std::vector<ShaderPipeline*> OctreePass::pipelines() {
    std::vector<ShaderPipeline*> result{&scene_, &shadow_};
    if (rays_) {
        result.push_back(&*rays_);
    }
    return result;
}

} // namespace plato::render
