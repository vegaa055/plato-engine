#include "terrain_pass.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <utility>

#include "space_data.hpp"

namespace plato::render {

namespace {

ShaderPipelineConfig config(bool with_rays) {
    return {.shader = with_rays ? "terrain_rays" : "terrain",
            .name = with_rays ? "Terrain, rays" : "Terrain",
            .push_constant_size = sizeof(TerrainConstants),
            .depth_test = true,
            .depth_write = true,
            .cull_mode = VK_CULL_MODE_BACK_BIT};
}

} // namespace

Result<TerrainPatchHandle> TerrainStore::create(const rhi::Device& device,
                                                rhi::StagingUploader& uploader,
                                                std::span<const geometry::TerrainVertex> vertices) {
    if (vertices.size() != geometry::patch_vertices) {
        return fail(ErrorCode::InvalidArgument, "a terrain patch has {} vertices, not {}",
                    geometry::patch_vertices, vertices.size());
    }
    if (free_->empty()) {
        auto page =
            rhi::Buffer::create(device, {.name = std::format("Terrain patches {}", pages_.size()),
                                         .size = page_patches * patch_bytes,
                                         .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                  VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                  VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                         .memory = rhi::MemoryUsage::GpuOnly});
        if (!page) {
            return std::unexpected(std::move(page.error()));
        }
        const auto first = static_cast<u32>(pages_.size()) * page_patches;
        pages_.push_back(std::move(*page));
        for (u32 i = page_patches; i-- > 0;) {
            free_->push_back(first + i);
        }
    }
    const u32 slot = free_->back();
    if (auto uploaded = uploader.upload(pages_[slot / page_patches], std::as_bytes(vertices),
                                        (slot % page_patches) * patch_bytes);
        !uploaded) {
        return std::unexpected(std::move(uploaded.error()));
    }
    free_->pop_back();
    return patches_.emplace(slot);
}

void TerrainStore::destroy(TerrainPatchHandle patch, rhi::DeletionQueue& deletions,
                           u64 safe_after) {
    const u32* slot = patches_.get(patch);
    if (slot == nullptr) {
        return;
    }
    deletions.push(safe_after, [free = free_, slot = *slot] { free->push_back(slot); });
    patches_.erase(patch);
}

VkDeviceAddress TerrainStore::address(TerrainPatchHandle patch) const noexcept {
    const u32* slot = patches_.get(patch);
    return slot == nullptr ? 0
                           : pages_[*slot / page_patches].device_address() +
                                 (*slot % page_patches) * patch_bytes;
}

void TerrainStore::clear() noexcept {
    patches_ = {};
    free_ = std::make_shared<std::vector<u32>>();
    pages_.clear();
}

GpuTerrain make_terrain(const TerrainView& terrain, const Camera& camera,
                        const mat4& projection) noexcept {
    // The camera in the planet's axes, from its centre, split into whole grid units and the
    // rest. From far off it does not fit the grid's whole numbers; the rest is then large,
    // and so is the distance to everything.
    const dvec3 eye = glm::conjugate(terrain.orientation) * (camera.position - terrain.position);
    const dvec3 whole =
        glm::clamp(glm::round(eye / terrain.unit), dvec3(-0x1.0p30), dvec3(0x1.0p30));
    const mat3 axes(glm::mat3_cast(terrain.orientation));
    return {.clip_from_world = projection * camera.view_rotation(),
            .axis_x = vec4(axes[0], 0.0F),
            .axis_y = vec4(axes[1], 0.0F),
            .axis_z = vec4(axes[2], 0.0F),
            .centre = vec4(to_camera_relative(terrain.position, camera.position),
                           static_cast<f32>(terrain.unit)),
            .camera_low = vec4(vec3(eye - whole * terrain.unit), 0.0F),
            .camera = ivec4(ivec3(whole), 0),
            .steep_color = vec4(terrain.steep_color, terrain.show_levels ? 1.0F : 0.0F),
            .steep = vec4(terrain.steep_from, terrain.steep_to, 0.0F, 0.0F)};
}

GpuTerrainPatch make_terrain_patch(const TerrainPatchView& patch,
                                   VkDeviceAddress vertices) noexcept {
    const f32 range = patch.morph_end - patch.morph_start;
    return {.vertices = vertices,
            .morph_start = patch.morph_start,
            .morph_scale = range > 0.0F ? 1.0F / range : 0.0F,
            .coarser = patch.coarser,
            .finer = patch.finer,
            .level = patch.level};
}

Result<TerrainPass> TerrainPass::create(const rhi::Device& device, ShaderLibrary& shaders,
                                        rhi::StagingUploader& uploader, VkFormat color,
                                        VkFormat depth) {
    auto pipeline = ShaderPipeline::create(device, shaders, config(false), color, depth);
    if (!pipeline) {
        return std::unexpected(std::move(pipeline.error()));
    }
    const std::vector<u16> triangles = geometry::patch_indices();
    const std::span<const std::byte> bytes = std::as_bytes(std::span(triangles));
    auto indices = rhi::Buffer::create(
        device, {.name = "Terrain indices",
                 .size = bytes.size(),
                 .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                 .memory = rhi::MemoryUsage::GpuOnly});
    if (!indices) {
        return std::unexpected(std::move(indices.error()));
    }
    if (auto uploaded = uploader.upload(*indices, bytes); !uploaded) {
        return std::unexpected(std::move(uploaded.error()));
    }
    return TerrainPass(device, shaders, std::move(*pipeline), std::move(*indices));
}

std::vector<ShaderPipeline*> TerrainPass::pipelines() {
    std::vector<ShaderPipeline*> result{&pipeline_};
    if (rays_) {
        result.push_back(&*rays_);
    }
    return result;
}

Result<TerrainPassStats> TerrainPass::record(VkCommandBuffer cmd, VkExtent2D extent,
                                             const FrameView& view, const TerrainStore& store,
                                             const FrameLight& light, VkDescriptorSet lit,
                                             const SpaceData& space, rhi::Buffer& frame_buffer) {
    TerrainPassStats stats;
    usize most = 0;
    for (const TerrainView& terrain : view.terrain) {
        most += terrain.patches.size();
    }
    if (most == 0) {
        return stats;
    }
    if (light.rays != 0 && !rays_) {
        auto made = ShaderPipeline::create(*device_, *shaders_, config(true),
                                           pipeline_.color_format(), pipeline_.depth_format());
        if (!made) {
            return std::unexpected(std::move(made.error()));
        }
        rays_.emplace(std::move(*made));
    }
    // The lights, then a GpuTerrain each, then every patch.
    const u64 terrains_at = sizeof(GpuFrame);
    const u64 patches_at = terrains_at + view.terrain.size() * sizeof(GpuTerrain);
    const u64 size = patches_at + most * sizeof(GpuTerrainPatch);
    if (frame_buffer.size() < size) {
        auto grown =
            rhi::Buffer::create(*device_, {.name = "Terrain frame data",
                                           .size = std::max<u64>(size + size / 2, 64 * 1024),
                                           .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = rhi::MemoryUsage::Upload});
        if (!grown) {
            return std::unexpected(std::move(grown.error()));
        }
        frame_buffer = std::move(*grown);
    }
    std::byte* bytes = frame_buffer.mapped().data();
    const VkDeviceAddress base = frame_buffer.device_address();
    const GpuFrame frame = make_frame(view, extent, light);
    std::memcpy(bytes, &frame, sizeof(frame));

    const rhi::GraphicsPipeline& pipeline = (light.rays != 0 ? *rays_ : pipeline_).pipeline();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    pipeline.bind_set(cmd, 0, lit);
    vkCmdBindIndexBuffer(cmd, indices_.handle(), 0, VK_INDEX_TYPE_UINT16);
    const f32 aspect = static_cast<f32>(extent.width) / static_cast<f32>(extent.height);
    const mat4 projection = view.camera.projection(aspect);
    u64 next = patches_at;
    for (usize t = 0; t < view.terrain.size(); ++t) {
        const TerrainView& terrain = view.terrain[t];
        const u64 first = next;
        u32 count = 0;
        for (const TerrainPatchView& patch : terrain.patches) {
            const VkDeviceAddress vertices = store.address(patch.patch);
            if (vertices == 0) {
                continue;
            }
            const GpuTerrainPatch gpu = make_terrain_patch(patch, vertices);
            std::memcpy(bytes + next, &gpu, sizeof(gpu));
            next += sizeof(gpu);
            ++count;
        }
        if (count == 0) {
            continue;
        }
        GpuTerrain gpu = make_terrain(terrain, view.camera, projection);
        gpu.steep.z = space.shades(terrain.position, view) ? 1.0F : 0.0F;
        gpu.patches = base + first;
        gpu.frame = base;
        const u64 at = terrains_at + t * sizeof(GpuTerrain);
        std::memcpy(bytes + at, &gpu, sizeof(gpu));
        const TerrainConstants constants{.terrain = base + at};
        pipeline.push(cmd, &constants, sizeof(constants));
        vkCmdDrawIndexed(cmd, geometry::patch_triangles * 3, count, 0, 0, 0);
        stats.patches += count;
        stats.triangles += u64{count} * geometry::patch_triangles;
    }
    return stats;
}

} // namespace plato::render
