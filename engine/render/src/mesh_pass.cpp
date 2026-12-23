#include "mesh_pass.hpp"

#include <plato/core/log.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <utility>

namespace plato::render {

namespace {

constexpr MaterialKey default_key{};

/// The parts of a frame's buffer, one after the other.
struct FrameLayout {
    u64 size = 0;
    /// Room for `count` of T; where it begins. An empty part has room for one all the same: its
    /// address is then not past the end.
    template <typename T>
    u64 add(usize count) {
        // Each begins on 16 bytes.
        const u64 bytes = (std::max<usize>(count, 1) * sizeof(T) + 15) / 16 * 16;
        return std::exchange(size, size + bytes);
    }
};

/// Batch `index`, as many draws as the GPU wrote.
void draw_batch(VkCommandBuffer cmd, std::span<const DrawBatch> batches, usize index,
                const IndirectDraws& written) {
    constexpr u32 stride = sizeof(VkDrawIndexedIndirectCommand);
    const DrawBatch& batch = batches[index];
    vkCmdDrawIndexedIndirectCount(
        cmd, written.buffer, written.draws + u64{batch.first_group} * GpuCullGroup::slots * stride,
        written.buffer, written.numbers + index * sizeof(u32), batch.groups * GpuCullGroup::slots,
        stride);
}

std::string pipeline_name(const MaterialKey& key) {
    return std::format("Meshes ({}{}{})", to_string(key.model),
                       key.double_sided ? ", double-sided" : "",
                       key.blend == MaterialBlend::Additive ? ", additive" : "");
}

} // namespace

Result<GpuMaterialEntry> make_material(const MaterialDef& def, std::string_view name) {
    if (auto valid = def.validate(); !valid) {
        return fail(valid.error().code, "material '{}': {}", name, valid.error().message);
    }
    GpuMaterialEntry entry;
    entry.key = {.model = *parse_shading(def.shading),
                 .double_sided = def.double_sided,
                 .blend = *parse_blend(def.blend)};
    entry.gpu = {.base_color = vec4(def.base_color, 1.0F),
                 .emissive = vec4(def.emissive, 0.0F),
                 .params = vec4(def.roughness, def.metallic, def.specular, def.shininess)};
    entry.name = std::string(name);
    return entry;
}

GpuInstance make_instance(const MeshInstance& instance, const Camera& camera) noexcept {
    // Position relative to the camera: subtracted in double, then in two floats. Beside a
    // large mesh its middle is far away, and one float would move in steps one can see.
    const vec3 relative = to_camera_relative(instance.position, camera.position);
    const vec3 low((instance.position - camera.position) - dvec3(relative));
    const dmat3 rotation_scale =
        glm::mat3_cast(instance.orientation) * dmat3(glm::scale(dmat4(1.0), instance.scale));
    mat4 model{mat3(rotation_scale)};
    model[3] = vec4(relative, 1.0F);
    const mat4 rows = glm::transpose(model);

    // Normals need the inverse transpose, or non-uniform scale bends them.
    const mat3 normal{glm::transpose(glm::inverse(rotation_scale))};
    return {.world_x = rows[0],
            .world_y = rows[1],
            .world_z = rows[2],
            .normal_x = vec4(normal[0], low.x),
            .normal_y = vec4(normal[1], low.y),
            .normal_z = vec4(normal[2], low.z),
            .tint = vec4(instance.tint, 1.0F)};
}

u64 packed_size(const MeshData& mesh, usize meshlets) noexcept {
    const u64 vertices = (mesh.vertices.size() * sizeof(Vertex) + PackedMesh::alignment - 1) /
                         PackedMesh::alignment * PackedMesh::alignment;
    return vertices + meshlets * sizeof(GpuMeshlet) + mesh.indices.size() * sizeof(u32);
}

PackedMesh pack_mesh(const MeshData& mesh, std::span<const geometry::Meshlet> meshlets,
                     u64 offset) {
    PackedMesh packed;
    packed.bytes.resize(packed_size(mesh, meshlets.size()));
    std::memcpy(packed.bytes.data(), mesh.vertices.data(), mesh.vertices.size() * sizeof(Vertex));
    const u64 index_bytes = mesh.indices.size() * sizeof(u32);
    const u64 indices = packed.bytes.size() - index_bytes;
    packed.meshlets = indices - meshlets.size() * sizeof(GpuMeshlet);
    const auto first_index = static_cast<u32>((offset + indices) / sizeof(u32));
    for (usize m = 0; m < meshlets.size(); ++m) {
        const geometry::Meshlet& meshlet = meshlets[m];
        const GpuMeshlet gpu{.sphere = vec4(meshlet.centre, meshlet.radius),
                             .cone = vec4(meshlet.cone_axis, meshlet.cone_cutoff),
                             .first_index = first_index + meshlet.first_index,
                             .index_count = meshlet.index_count};
        std::memcpy(packed.bytes.data() + packed.meshlets + m * sizeof(gpu), &gpu, sizeof(gpu));
    }
    std::memcpy(packed.bytes.data() + indices, mesh.indices.data(), index_bytes);
    return packed;
}

GpuFrame make_frame(const Lighting& lighting, const CascadeSet& cascades, u32 map_size) noexcept {
    const f32 length = glm::length(lighting.sun_direction);
    const vec3 direction = length > 0.0F ? lighting.sun_direction / length : vec3(0, 1, 0);
    GpuFrame frame{.sun_direction = vec4(direction, 0.0F),
                   .sun_color = vec4(lighting.sun_color, 0.0F),
                   .fill_color = vec4(lighting.fill_color, 0.0F),
                   .ambient = vec4(lighting.ambient, 0.0F)};
    const u32 count = map_size > 0 ? std::min(cascades.count, max_cascades) : 0U;
    for (u32 c = 0; c < count; ++c) {
        const ShadowCascade& cascade = cascades.cascades[c];
        frame.cascades[c] = cascade.clip_from_world;
        frame.cascade_texels[static_cast<int>(c)] = cascade.texel;
        frame.cascade_depth_scale[static_cast<int>(c)] = cascade.clip_per_metre.z;
    }
    const Shadows& shadows = lighting.shadows;
    frame.shadow = vec4(static_cast<f32>(count), std::clamp(shadows.softness, 0.0F, 4.0F),
                        std::clamp(shadows.bias, 0.0F, 10.0F), shadows.distance);
    frame.shadow2 = vec4(map_size > 0 ? 1.0F / static_cast<f32>(map_size) : 0.0F,
                         shadows.show_cascades ? 1.0F : 0.0F, 0.0F, 0.0F);
    return frame;
}

void set_sky_light(GpuFrame& frame, const FrameView& view) noexcept {
    const mat3 rows = glm::transpose(mat3(glm::mat3_cast(view.sky_orientation)));
    frame.sky_x = vec4(rows[0], 0.0F);
    frame.sky_y = vec4(rows[1], 0.0F);
    frame.sky_z = vec4(rows[2], 0.0F);
    frame.sky_light = vec4(view.sky.background_color, 1.0F) * view.lighting.sky_light;
}

void MeshletList::clear() {
    batches_.clear();
    runs_.clear();
    groups_.clear();
    slots_ = 0;
    meshlets_ = 0;
}

void MeshletList::add(u32 pipeline, u32 page, u32 instance, u32 meshlets, bool both_sides) {
    constexpr u32 most = GpuCullBatch::most_groups * GpuCullGroup::slots;
    const auto in_batch = [this] {
        return slots_ - batches_.back().first_group * GpuCullGroup::slots;
    };
    meshlets_ += meshlets;
    u32 done = 0;
    while (done < meshlets) {
        if (batches_.empty() || batches_.back().pipeline != pipeline ||
            batches_.back().page != page || in_batch() == most) {
            const auto group = static_cast<u32>(groups_.size());
            slots_ = group * GpuCullGroup::slots; // the last group's rest stays empty
            batches_.push_back({.pipeline = pipeline, .page = page, .first_group = group});
        }
        const u32 count = std::min(meshlets - done, most - in_batch());
        runs_.push_back({.instance = instance,
                         .first_slot = slots_,
                         .count = count | (both_sides ? GpuMeshletRun::both_sides : 0U),
                         .first_meshlet = done});
        slots_ += count;
        done += count;
        while (groups_.size() * GpuCullGroup::slots < slots_) {
            groups_.push_back({.first_run = static_cast<u32>(runs_.size() - 1),
                               .batch = static_cast<u32>(batches_.size() - 1)});
            ++batches_.back().groups;
        }
    }
}

void sort_draws(std::vector<DrawItem>& draws) {
    std::ranges::sort(draws, [](const DrawItem& a, const DrawItem& b) {
        if (a.pipeline != b.pipeline) {
            return a.pipeline < b.pipeline;
        }
        if (a.page != b.page) {
            return a.page < b.page;
        }
        if (a.mesh != b.mesh) {
            return a.mesh < b.mesh;
        }
        return a.source < b.source;
    });
}

Result<MeshPass> MeshPass::create(const rhi::Device& device, ShaderLibrary& shaders, VkFormat color,
                                  VkFormat depth) {
    MeshPass pass(device, shaders);
    if (auto built = pass.ensure_pipeline(default_key, color, depth); !built) {
        return std::unexpected(std::move(built.error()));
    }
    return pass;
}

Result<> MeshPass::ensure_pipeline(const MaterialKey& key, VkFormat color, VkFormat depth) {
    if (pipelines_.contains(key.packed())) {
        return {};
    }
    const bool additive = key.blend == MaterialBlend::Additive;
    auto pipeline = ShaderPipeline::create(
        *device_, *shaders_,
        {.shader = "mesh",
         .name = pipeline_name(key),
         .push_constant_size = sizeof(DrawConstants),
         .depth_test = true,
         .depth_write = !additive, // glows add up behind each other
         .cull_mode = static_cast<VkCullModeFlags>(key.double_sided ? VK_CULL_MODE_NONE
                                                                    : VK_CULL_MODE_BACK_BIT),
         .blend = additive ? rhi::BlendMode::Additive : rhi::BlendMode::Opaque,
         .fragment_entry = std::format("fs_{}", to_string(key.model))},
        color, depth);
    if (!pipeline) {
        return fail(pipeline.error().code, "{}: {}", pipeline_name(key), pipeline.error().message);
    }
    pipelines_.emplace(key.packed(), std::move(*pipeline));
    return {};
}

Result<> MeshPass::prepare(VkExtent2D extent, const FrameView& view, const MeshStore& meshes,
                           const MaterialStore& materials, MaterialHandle default_material,
                           const CascadeSet& cascades, u32 shadow_map_size, const CullViews& views,
                           VkDeviceAddress space, rhi::Buffer& frame_buffer) {
    items_.clear();
    records_.clear();
    opaque_.clear();
    blended_.clear();
    casters_.clear();
    to_cull_ = {};
    const GpuMaterialEntry* fallback = materials.get(default_material);
    const auto material_of = [&](const MeshInstance& instance) {
        const GpuMaterialEntry* material = materials.get(instance.material);
        return material != nullptr ? material : fallback;
    };

    // What to draw, in the order to draw it.
    for (usize i = 0; i < view.meshes.size(); ++i) {
        const MeshInstance& instance = view.meshes[i];
        const GpuMaterialEntry* material = material_of(instance);
        const GpuMesh* mesh = meshes.get(instance.mesh);
        if (mesh == nullptr || material == nullptr) {
            continue;
        }
        const u32 key = material->key.packed();
        items_.push_back({.pipeline = pipelines_.contains(key) ? key : default_key.packed(),
                          .mesh = instance.mesh.index(),
                          .source = static_cast<u32>(i),
                          .page = mesh->range.page});
    }
    if (items_.empty()) {
        return {};
    }
    sort_draws(items_);

    // Their meshlets.
    u32 last_mesh = ~0U;
    for (usize d = 0; d < items_.size(); ++d) {
        const DrawItem& item = items_[d];
        const MeshInstance& instance = view.meshes[item.source];
        const GpuMesh& mesh = *meshes.get(instance.mesh);
        const MaterialKey& key = material_of(instance)->key;
        if (item.mesh != last_mesh || records_.empty()) {
            last_mesh = item.mesh;
            records_.push_back(mesh.record);
        }
        const auto index = static_cast<u32>(d);
        // Mirrored, its triangles wind the other way: the cones would have it the wrong way
        // round.
        const bool mirrored = instance.scale.x * instance.scale.y * instance.scale.z <= 0.0;
        const bool blended = item.pipeline >= static_cast<u32>(MaterialBlend::Additive) << 8U;
        (blended ? blended_ : opaque_)
            .add(item.pipeline, item.page, index, mesh.meshlets, key.double_sided || mirrored);
        if (instance.cast_shadows && key.blend == MaterialBlend::Opaque && cascades.count > 0) {
            casters_.add(0, item.page, index, mesh.meshlets, true);
        }
    }

    // The frame's buffer: lights, how it is culled, the material table (dense, as the store
    // keeps it), one instance per item in their order, the meshes, the meshlets.
    FrameLayout layout;
    const u64 frame_at = layout.add<GpuFrame>(1);
    const u64 views_at = layout.add<CullViews>(1);
    const u64 materials_at = layout.add<GpuMaterial>(materials.size());
    const u64 instances_at = layout.add<GpuInstance>(items_.size());
    const u64 records_at = layout.add<GpuMeshRecord>(records_.size());
    struct ListAt {
        u64 runs = 0;
        u64 groups = 0;
        u64 batches = 0;
    };
    const auto room_for = [&layout](const MeshletList& list) -> ListAt {
        return {.runs = layout.add<GpuMeshletRun>(list.runs().size()),
                .groups = layout.add<GpuCullGroup>(list.groups().size()),
                .batches = layout.add<GpuCullBatch>(list.batches().size())};
    };
    const ListAt opaque_at = room_for(opaque_);
    const ListAt blended_at = room_for(blended_);
    const ListAt casters_at = room_for(casters_);
    if (frame_buffer.size() < layout.size) {
        auto grown = rhi::Buffer::create(
            *device_, {.name = "Mesh frame data",
                       .size = std::max<u64>(layout.size + layout.size / 2, 64 * 1024),
                       .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                       .memory = rhi::MemoryUsage::Dynamic});
        if (!grown) {
            return std::unexpected(std::move(grown.error()));
        }
        frame_buffer = std::move(*grown);
    }
    std::byte* bytes = frame_buffer.mapped().data();
    const auto copy = [bytes]<typename T>(u64 at, const std::vector<T>& from) {
        if (!from.empty()) {
            std::memcpy(bytes + at, from.data(), from.size() * sizeof(T));
        }
    };
    const f32 aspect = static_cast<f32>(extent.width) / static_cast<f32>(extent.height);
    GpuFrame frame = make_frame(view.lighting, cascades, shadow_map_size);
    set_sky_light(frame, view);
    frame.clip_from_world = view.camera.projection(aspect) * view.camera.view_rotation();
    frame.space = space;
    frame.in_space = space != 0 ? 1 : 0;
    std::memcpy(bytes + frame_at, &frame, sizeof(frame));
    std::memcpy(bytes + views_at, &views, sizeof(views));
    const auto table = materials.values();
    for (usize m = 0; m < table.size(); ++m) {
        std::memcpy(bytes + materials_at + m * sizeof(GpuMaterial), &table[m].gpu,
                    sizeof(GpuMaterial));
    }
    u32 record = 0;
    for (usize d = 0; d < items_.size(); ++d) {
        const MeshInstance& instance = view.meshes[items_[d].source];
        record += d > 0 && items_[d].mesh != items_[d - 1].mesh ? 1U : 0U;
        GpuInstance gpu = make_instance(instance, view.camera);
        gpu.material = static_cast<u32>(material_of(instance) - table.data());
        gpu.mesh = record;
        std::memcpy(bytes + instances_at + d * sizeof(GpuInstance), &gpu, sizeof(gpu));
    }
    copy(records_at, records_);

    const VkDeviceAddress base = frame_buffer.device_address();
    const auto put = [&](const MeshletList& list, const ListAt& at) -> CullList {
        copy(at.runs, list.runs());
        copy(at.groups, list.groups());
        const std::span<const DrawBatch> batches = list.batches();
        for (usize b = 0; b < batches.size(); ++b) {
            const GpuCullBatch batch{.first_group = batches[b].first_group,
                                     .groups = batches[b].groups};
            std::memcpy(bytes + at.batches + b * sizeof(batch), &batch, sizeof(batch));
        }
        return {.runs = base + at.runs,
                .groups = base + at.groups,
                .batches = base + at.batches,
                .run_count = static_cast<u32>(list.runs().size()),
                .group_count = static_cast<u32>(list.groups().size()),
                .batch_count = static_cast<u32>(batches.size())};
    };
    constants_ = {.frame = base + frame_at,
                  .instances = base + instances_at,
                  .materials = base + materials_at,
                  .meshes = base + records_at};
    to_cull_ = {.views = base + views_at,
                .instances = constants_.instances,
                .meshes = constants_.meshes,
                .opaque = put(opaque_, opaque_at),
                .blended = put(blended_, blended_at),
                .casters = put(casters_, casters_at)};
    return {};
}

u32 MeshPass::record(VkCommandBuffer cmd, std::span<const DrawBatch> batches,
                     const IndirectDraws& written, const rhi::BufferHeap& heap,
                     VkDescriptorSet lit) const {
    u32 bound = 0;
    u32 last_page = ~0U;
    const rhi::GraphicsPipeline* last_pipeline = nullptr;
    for (usize b = 0; b < batches.size(); ++b) {
        const DrawBatch& batch = batches[b];
        const rhi::GraphicsPipeline& pipeline = pipelines_.at(batch.pipeline).pipeline();
        if (&pipeline != last_pipeline) {
            last_pipeline = &pipeline;
            ++bound;
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
            if (lit != VK_NULL_HANDLE) {
                pipeline.bind_set(cmd, 0, lit); // unlit ones do not read it
            }
            pipeline.push(cmd, &constants_, sizeof(constants_));
        }
        if (batch.page != last_page) {
            last_page = batch.page;
            vkCmdBindIndexBuffer(cmd, heap.page(batch.page).handle(), 0, VK_INDEX_TYPE_UINT32);
        }
        draw_batch(cmd, batches, b, written);
    }
    return bound;
}

void MeshPass::record_casters(VkCommandBuffer cmd, const rhi::GraphicsPipeline& depth_only,
                              u32 index, const IndirectDraws& written,
                              const rhi::BufferHeap& heap) const {
    const std::span<const DrawBatch> batches = casters_.batches();
    if (batches.empty()) {
        return;
    }
    DrawConstants constants = constants_;
    constants.cascade = index;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_only.handle());
    depth_only.push(cmd, &constants, sizeof(constants));
    for (usize b = 0; b < batches.size(); ++b) {
        vkCmdBindIndexBuffer(cmd, heap.page(batches[b].page).handle(), 0, VK_INDEX_TYPE_UINT32);
        draw_batch(cmd, batches, b, written);
    }
}

std::vector<ShaderPipeline*> MeshPass::pipelines() {
    std::vector<ShaderPipeline*> result;
    result.reserve(pipelines_.size());
    for (auto& [key, pipeline] : pipelines_) {
        result.push_back(&pipeline);
    }
    return result;
}

} // namespace plato::render
