#include "ray_scene.hpp"

#include <plato/core/log.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "octree_pass.hpp"

namespace plato::render {

namespace {

/// Which rays see an instance. Must match rays.slang.
constexpr u32 casts_shadows = 1;
constexpr u32 is_seen = 2;

/// Builds share scratch memory in rounds of no more than this (but at least one build).
constexpr u64 most_scratch = u64{64} * 1024 * 1024;

constexpr u64 round_up(u64 value, u64 to) noexcept {
    return (value + to - 1) / to * to;
}

} // namespace

GpuRays make_rays(const FrameView& view, u32 height) noexcept {
    const Rays& rays = view.rays;
    const auto samples = [](u32 wanted) {
        return static_cast<f32>(std::clamp(wanted, 1U, most_ray_samples));
    };
    const Shadows& shadows = view.lighting.shadows;
    const bool sun_blocked = shadows.enabled && shadows.caster_reach > 0.0F;
    const auto pixel = static_cast<f32>(2.0 * std::tan(view.camera.vertical_fov * 0.5) /
                                        static_cast<f64>(std::max(height, 1U)));
    // As large as the sun is: where it is a ball, as that one is from the camera.
    f64 sun = glm::radians(static_cast<f64>(view.sky.sun_diameter) * 0.5);
    if (view.space.sun.radius > 0.0) {
        const f64 distance = glm::length(view.space.sun.position - view.camera.position);
        sun = std::asin(std::min(view.space.sun.radius / std::max(distance, 1e-3), 1.0));
    }
    return {.flags = (rays.shadows ? GpuRays::shadows : 0U) |
                     (rays.reflections ? GpuRays::reflections : 0U) |
                     (sun_blocked ? GpuRays::sun_blocked : 0U),
            .shadow = vec4(samples(rays.shadow_samples), sun_blocked ? shadows.caster_reach : 0.0F,
                           static_cast<f32>(std::clamp(sun, 0.0, 0.5)), pixel),
            .reflection = vec4(samples(rays.reflection_samples),
                               std::clamp(rays.max_roughness, 0.0F, 1.0F), 0.0F, 0.0F)};
}

RayScene::RayScene(const rhi::Device& device)
    : device_(&device)
    , heap_(device, {.name = "Acceleration structures",
                     .page_size = u64{16} * 1024 * 1024,
                     .usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR}) {}

Result<VkDeviceAddress> RayScene::begin(const FrameView& view, VkExtent2D extent,
                                        rhi::Buffer& frame_buffer, rhi::DeletionQueue& deletions,
                                        u64 in_use_until) {
    deletions_ = &deletions;
    in_use_until_ = in_use_until;
    builds_.clear();
    count_ = 0;
    moving_ = 0;
    // The GpuRays, what shaders need of each instance, and the list the scene is built from.
    room_ = static_cast<u32>(view.meshes.size() + view.octrees.size());
    list_at_ = sizeof(GpuRays);
    instances_at_ = list_at_ + u64{room_} * sizeof(GpuRayInstance);
    const u64 size =
        instances_at_ + std::max(room_, 1U) * sizeof(VkAccelerationStructureInstanceKHR);
    if (frame_buffer.size() < size) {
        auto grown = rhi::Buffer::create(
            *device_,
            {.name = "Ray frame data",
             .size = std::max<u64>(size + size / 2, 64 * 1024),
             .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR,
             .memory = rhi::MemoryUsage::Dynamic});
        if (!grown) {
            return std::unexpected(std::move(grown.error()));
        }
        frame_buffer = std::move(*grown);
    }
    bytes_ = frame_buffer.mapped().data();
    address_ = frame_buffer.device_address();
    rays_ = make_rays(view, extent.height);
    // Until add_to() has it all, there is nothing to trace.
    constexpr GpuRays none;
    std::memcpy(bytes_, &none, sizeof(none));
    return address_;
}

Result<RayScene::Structure> RayScene::make(std::string_view name,
                                           const rhi::AccelerationInput& input, u64 size) {
    const auto range = heap_.allocate(size, rhi::AccelerationStructure::alignment);
    if (!range) {
        return std::unexpected(range.error());
    }
    auto structure =
        rhi::AccelerationStructure::create(*device_, {.name = name,
                                                      .type = input.type(),
                                                      .buffer = heap_.page(range->page).handle(),
                                                      .offset = range->offset,
                                                      .size = size});
    if (!structure) {
        heap_.free(*range);
        return std::unexpected(std::move(structure.error()));
    }
    return Structure{.range = *range, .structure = std::move(*structure)};
}

void RayScene::retire(Structure&& old, rhi::DeletionQueue& deletions, u64 safe_after) {
    if (old.structure.handle() == VK_NULL_HANDLE) {
        return;
    }
    deletions.push(safe_after, [heap = &heap_, range = old.range,
                                structure = std::move(old.structure)]() mutable {
        structure = {};
        heap->free(range);
    });
    old = {};
}

void RayScene::build(const rhi::AccelerationInput& input, u64 scratch, const Structure& into) {
    builds_.push_back({.input = input, .target = into.structure.handle(), .scratch = scratch});
}

void RayScene::put(const std::array<vec4, 3>& rows, const Structure& structure, bool casts,
                   const GpuRayInstance& what) {
    if (count_ == room_) {
        return;
    }
    VkAccelerationStructureInstanceKHR instance{};
    for (usize r = 0; r < rows.size(); ++r) {
        std::memcpy(static_cast<void*>(instance.transform.matrix[r]), &rows[r], sizeof(vec4));
    }
    instance.instanceCustomIndex = count_ & 0xFFFFFFU;
    instance.mask = (casts ? casts_shadows : 0U) | is_seen;
    instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    instance.accelerationStructureReference = structure.structure.address();
    std::memcpy(bytes_ + instances_at_ + count_ * sizeof(instance), &instance, sizeof(instance));
    std::memcpy(bytes_ + list_at_ + count_ * sizeof(what), &what, sizeof(what));
    ++count_;
}

Result<const RayScene::Structure*> RayScene::of_mesh(MeshHandle handle, const GpuMesh& mesh) {
    if (const auto kept = meshes_.find(handle); kept != meshes_.end()) {
        return &kept->second;
    }
    const auto input = rhi::AccelerationInput::triangles({.vertices = mesh.record.vertices,
                                                          .vertex_count = mesh.vertices,
                                                          .vertex_stride = sizeof(Vertex),
                                                          .indices = mesh.triangles,
                                                          .triangle_count = mesh.triangle_count});
    const rhi::AccelerationSizes sizes = input.sizes(*device_);
    auto made = make(mesh.name, input, sizes.structure);
    if (!made) {
        return std::unexpected(std::move(made.error()));
    }
    const auto it = meshes_.emplace(handle, std::move(*made)).first;
    build(input, sizes.scratch, it->second);
    return &it->second;
}

Result<const RayScene::Structure*> RayScene::of_moved(const GpuMesh& mesh,
                                                      VkDeviceAddress vertices) {
    const auto input = rhi::AccelerationInput::triangles({.vertices = vertices,
                                                          .vertex_count = mesh.vertices,
                                                          .vertex_stride = sizeof(Vertex),
                                                          .indices = mesh.triangles,
                                                          .triangle_count = mesh.triangle_count},
                                                         true);
    const rhi::AccelerationSizes sizes = input.sizes(*device_);
    if (moving_ == moved_.size()) {
        moved_.emplace_back();
    }
    Structure& structure = moved_[moving_];
    if (structure.structure.size() < sizes.structure) {
        auto made = make("Moved mesh", input, sizes.structure);
        if (!made) {
            return std::unexpected(std::move(made.error()));
        }
        retire(std::exchange(structure, std::move(*made)), *deletions_, in_use_until_);
    }
    ++moving_;
    build(input, sizes.scratch, structure);
    return &structure;
}

Result<> RayScene::add(const FrameView& view, const MeshPass& pass, const MeshStore& meshes) {
    const std::span<const DrawItem> items = pass.items();
    for (usize i = 0; i < items.size(); ++i) {
        // Glows are not in the way of anything.
        if (is_blended(items[i].pipeline)) {
            continue;
        }
        const MeshInstance& instance = view.meshes[items[i].source];
        const GpuMesh* found = meshes.get(instance.mesh);
        if (found == nullptr || found->triangle_count == 0) {
            continue;
        }
        const GpuMesh& mesh = *found;
        const VkDeviceAddress vertices = pass.vertices(i);
        const auto structure = vertices != mesh.record.vertices ? of_moved(mesh, vertices)
                                                                : of_mesh(instance.mesh, mesh);
        if (!structure) {
            return std::unexpected(structure.error());
        }
        const GpuInstance rows = make_instance(instance, view.camera);
        put({rows.world_x, rows.world_y, rows.world_z}, **structure, instance.cast_shadows,
            {.instance = pass.instance(i), .vertices = vertices, .indices = mesh.triangles});
    }
    rays_.materials = pass.materials();
    return {};
}

Result<> RayScene::add(const OctreePass& pass) {
    if (pass.instances().empty()) {
        return {};
    }
    if (box_.structure.handle() == VK_NULL_HANDLE) {
        auto data = rhi::Buffer::create(
            *device_,
            {.name = "Octrees' box",
             .size = sizeof(VkAabbPositionsKHR),
             .usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
                      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
             .memory = rhi::MemoryUsage::Upload});
        if (!data) {
            return std::unexpected(std::move(data.error()));
        }
        constexpr VkAabbPositionsKHR unit{
            .minX = 0.0F, .minY = 0.0F, .minZ = 0.0F, .maxX = 1.0F, .maxY = 1.0F, .maxZ = 1.0F};
        std::memcpy(data->mapped().data(), &unit, sizeof(unit));
        const auto input = rhi::AccelerationInput::boxes(data->device_address(), 1);
        const rhi::AccelerationSizes sizes = input.sizes(*device_);
        auto made = make("Octrees' box", input, sizes.structure);
        if (!made) {
            return std::unexpected(std::move(made.error()));
        }
        box_ = std::move(*made);
        box_data_ = std::move(*data);
        build(input, sizes.scratch, box_);
    }
    const std::span<const GpuOctreeInstance> instances = pass.instances();
    for (usize i = 0; i < instances.size(); ++i) {
        const GpuOctreeInstance& octree = instances[i];
        // The box is 1 across: as large as all of its voxels.
        const auto side = static_cast<f32>(u32{1} << octree.levels);
        const vec4 scale(vec3(side), 1.0F);
        put({octree.instance.world_x * scale, octree.instance.world_y * scale,
             octree.instance.world_z * scale},
            box_, pass.casts(i),
            {.instance = pass.instance(i),
             .nodes = octree.nodes,
             .levels = octree.levels,
             .voxels_per_metre = octree.voxels_per_metre});
    }
    if (rays_.materials == 0) {
        rays_.materials = pass.materials();
    }
    return {};
}

Result<> RayScene::add_to(RenderGraph& graph, const SkinPass* skins) {
    const auto input = rhi::AccelerationInput::instances(address_ + instances_at_, count_);
    if (all_.structure.handle() == VK_NULL_HANDLE || all_room_ < count_) {
        const u32 room = std::max(count_ + count_ / 2, 64U);
        const auto largest = rhi::AccelerationInput::instances(address_ + instances_at_, room);
        auto made = make("Scene for rays", largest, largest.sizes(*device_).structure);
        if (!made) {
            return std::unexpected(std::move(made.error()));
        }
        retire(std::exchange(all_, std::move(*made)), *deletions_, in_use_until_);
        all_room_ = room;
    }
    const u64 alignment = device_->scratch_alignment();
    u32 round = 0;
    u64 offset = 0;
    u64 most = 0;
    for (Build& build : builds_) {
        const u64 size = round_up(build.scratch, alignment);
        if (offset > 0 && offset + size > most_scratch) {
            ++round;
            offset = 0;
        }
        build.round = round;
        build.offset = offset;
        offset += size;
        most = std::max(most, offset);
    }
    // The scene itself comes after all of them.
    const u64 own = input.sizes(*device_).scratch;
    most = std::max(most, own) + alignment;
    if (scratch_.size() < most) {
        auto grown =
            rhi::Buffer::create(*device_, {.name = "Build scratch memory",
                                           .size = most + most / 4,
                                           .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = rhi::MemoryUsage::GpuOnly});
        if (!grown) {
            return std::unexpected(std::move(grown.error()));
        }
        deletions_->push(in_use_until_, [old = std::exchange(
                                             scratch_, std::move(*grown))]() mutable { old = {}; });
    }

    rays_.scene = all_.structure.address();
    rays_.instances = address_ + list_at_;
    std::memcpy(bytes_, &rays_, sizeof(rays_));

    graph_ = graph.import_buffer("Acceleration structures", state_);
    RenderPass& pass = graph.add_pass("Ray scene");
    pass.uses(graph_, Use::BuildWrite).keep();
    if (skins != nullptr) {
        skins->read_by(pass, Use::BuildRead);
    }
    pass.record([this, input, alignment](const PassContext& context) {
        const VkDeviceAddress scratch = round_up(scratch_.device_address(), alignment);
        std::vector<rhi::AccelerationBuild> at_once;
        for (usize b = 0; b < builds_.size(); ++b) {
            at_once.push_back({.input = builds_[b].input,
                               .target = builds_[b].target,
                               .scratch = scratch + builds_[b].offset});
            if (b + 1 == builds_.size() || builds_[b + 1].round != builds_[b].round) {
                rhi::build_acceleration(context.cmd, at_once);
                rhi::after_acceleration_build(context.cmd);
                at_once.clear();
            }
        }
        const rhi::AccelerationBuild all{
            .input = input, .target = all_.structure.handle(), .scratch = scratch};
        rhi::build_acceleration(context.cmd, std::span(&all, 1));
    });
    return {};
}

void RayScene::forget(MeshHandle mesh, rhi::DeletionQueue& deletions, u64 safe_after) {
    if (const auto kept = meshes_.find(mesh); kept != meshes_.end()) {
        retire(std::move(kept->second), deletions, safe_after);
        meshes_.erase(kept);
    }
}

void RayScene::release(rhi::DeletionQueue& deletions, u64 safe_after) {
    for (auto& [handle, structure] : meshes_) {
        retire(std::move(structure), deletions, safe_after);
    }
    meshes_.clear();
    for (Structure& structure : moved_) {
        retire(std::move(structure), deletions, safe_after);
    }
    moved_.clear();
    retire(std::exchange(box_, {}), deletions, safe_after);
    retire(std::exchange(all_, {}), deletions, safe_after);
    all_room_ = 0;
    deletions.push(safe_after,
                   [box = std::move(box_data_), scratch = std::move(scratch_)]() mutable {
                       box = {};
                       scratch = {};
                   });
    box_data_ = {};
    scratch_ = {};
    builds_.clear();
    count_ = 0;
}

} // namespace plato::render
