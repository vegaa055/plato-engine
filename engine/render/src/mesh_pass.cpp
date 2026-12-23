#include "mesh_pass.hpp"

#include <plato/core/log.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>

namespace plato::render {

namespace {

constexpr MaterialKey default_key{};

/// Byte offsets of the three parts of a frame's buffer.
struct FrameLayout {
    u64 frame = 0;
    u64 materials = 0;
    u64 instances = 0;
    u64 size = 0;
};

FrameLayout layout_for(usize materials, usize instances) {
    FrameLayout layout;
    layout.materials = sizeof(GpuFrame);
    layout.instances = layout.materials + std::max<usize>(materials, 1) * sizeof(GpuMaterial);
    layout.size = layout.instances + std::max<usize>(instances, 1) * sizeof(GpuInstance);
    return layout;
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

f32 bounding_radius(const MeshData& mesh) noexcept {
    f32 squared = 0.0F;
    for (const Vertex& vertex : mesh.vertices) {
        squared = std::max(squared, glm::dot(vertex.position, vertex.position));
    }
    return std::sqrt(squared);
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

void sort_draws(std::vector<DrawItem>& draws) {
    std::ranges::sort(draws, [](const DrawItem& a, const DrawItem& b) {
        if (a.pipeline != b.pipeline) {
            return a.pipeline < b.pipeline;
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
         .vertex_stride = sizeof(Vertex),
         .vertex_attributes = {{.location = 0,
                                .format = VK_FORMAT_R32G32B32_SFLOAT,
                                .offset = offsetof(Vertex, position)},
                               {.location = 1,
                                .format = VK_FORMAT_R32G32B32_SFLOAT,
                                .offset = offsetof(Vertex, normal)},
                               {.location = 2,
                                .format = VK_FORMAT_R32G32B32_SFLOAT,
                                .offset = offsetof(Vertex, color)}},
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

Result<MeshPassStats> MeshPass::prepare(VkExtent2D extent, const FrameView& view,
                                        const MeshStore& meshes, const MaterialStore& materials,
                                        MaterialHandle default_material, const CascadeSet& cascades,
                                        u32 shadow_map_size, rhi::Buffer& frame_buffer) {
    MeshPassStats stats;
    draws_.clear();
    draw_meshes_.clear();
    casters_.clear();
    const GpuMaterialEntry* fallback = materials.get(default_material);
    const auto material_of = [&](const MeshInstance& instance) {
        const GpuMaterialEntry* material = materials.get(instance.material);
        return material != nullptr ? material : fallback;
    };

    // What to draw, in the order to draw it.
    for (usize i = 0; i < view.meshes.size(); ++i) {
        const MeshInstance& instance = view.meshes[i];
        const GpuMaterialEntry* material = material_of(instance);
        if (!meshes.contains(instance.mesh) || material == nullptr) {
            continue;
        }
        const u32 key = material->key.packed();
        draws_.push_back({.pipeline = pipelines_.contains(key) ? key : default_key.packed(),
                          .mesh = instance.mesh.index(),
                          .source = static_cast<u32>(i)});
    }
    if (draws_.empty()) {
        return stats;
    }
    sort_draws(draws_);

    // The frame's buffer: lights, the material table (dense, as the store keeps it), then
    // one instance per draw in draw order.
    const FrameLayout layout = layout_for(materials.size(), draws_.size());
    if (frame_buffer.size() < layout.size) {
        auto grown = rhi::Buffer::create(
            *device_, {.name = "Mesh frame data",
                       .size = std::max<u64>(layout.size + layout.size / 2, 64 * 1024),
                       .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                       .memory = rhi::MemoryUsage::Upload});
        if (!grown) {
            return std::unexpected(std::move(grown.error()));
        }
        frame_buffer = std::move(*grown);
    }
    std::byte* bytes = frame_buffer.mapped().data();
    const f32 aspect = static_cast<f32>(extent.width) / static_cast<f32>(extent.height);
    GpuFrame frame = make_frame(view.lighting, cascades, shadow_map_size);
    set_sky_light(frame, view);
    frame.clip_from_world = view.camera.projection(aspect) * view.camera.view_rotation();
    std::memcpy(bytes + layout.frame, &frame, sizeof(frame));
    const auto table = materials.values();
    for (usize m = 0; m < table.size(); ++m) {
        std::memcpy(bytes + layout.materials + m * sizeof(GpuMaterial), &table[m].gpu,
                    sizeof(GpuMaterial));
    }
    u32 last_pipeline = ~0U;
    for (usize d = 0; d < draws_.size(); ++d) {
        const MeshInstance& instance = view.meshes[draws_[d].source];
        const GpuMaterialEntry* material = material_of(instance);
        GpuInstance gpu = make_instance(instance, view.camera);
        gpu.material = static_cast<u32>(material - table.data());
        std::memcpy(bytes + layout.instances + d * sizeof(GpuInstance), &gpu, sizeof(gpu));

        const GpuMesh* mesh = meshes.get(instance.mesh);
        draw_meshes_.push_back(instance.mesh);
        ++stats.draws;
        stats.triangles += mesh->index_count / 3;
        if (draws_[d].pipeline != last_pipeline) {
            last_pipeline = draws_[d].pipeline;
            ++stats.pipeline_binds;
        }
        if (instance.cast_shadows && material->key.blend == MaterialBlend::Opaque) {
            const dvec3 scale = glm::abs(instance.scale);
            casters_.push_back(
                {.draw = static_cast<u32>(d),
                 .centre = vec3(gpu.world_x.w, gpu.world_y.w, gpu.world_z.w),
                 .radius = mesh->radius * static_cast<f32>(std::max({scale.x, scale.y, scale.z}))});
        }
    }
    const VkDeviceAddress base = frame_buffer.device_address();
    constants_ = {.frame = base + layout.frame,
                  .instances = base + layout.instances,
                  .materials = base + layout.materials};
    return stats;
}

void MeshPass::record(VkCommandBuffer cmd, const MeshStore& meshes, VkDescriptorSet lit) const {
    // Bind each pipeline and mesh once.
    DrawConstants constants = constants_;
    const rhi::GraphicsPipeline* bound_pipeline = nullptr;
    const GpuMesh* bound_mesh = nullptr;
    for (usize d = 0; d < draws_.size(); ++d) {
        const rhi::GraphicsPipeline& pipeline = pipelines_.at(draws_[d].pipeline).pipeline();
        if (&pipeline != bound_pipeline) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
            pipeline.bind_set(cmd, 0, lit); // unlit pipelines have no set
            bound_pipeline = &pipeline;
        }
        const GpuMesh* mesh = meshes.get(draw_meshes_[d]);
        if (mesh != bound_mesh) {
            const VkBuffer vertex_buffer = mesh->vertices.handle();
            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertex_buffer, &offset);
            vkCmdBindIndexBuffer(cmd, mesh->indices.handle(), 0, VK_INDEX_TYPE_UINT32);
            bound_mesh = mesh;
        }
        constants.instance = static_cast<u32>(d);
        pipeline.push(cmd, &constants, sizeof(constants));
        vkCmdDrawIndexed(cmd, mesh->index_count, 1, 0, 0, 0);
    }
}

u32 MeshPass::record_casters(VkCommandBuffer cmd, const rhi::GraphicsPipeline& depth_only,
                             const MeshStore& meshes, u32 index,
                             const ShadowCascade& cascade) const {
    u32 drawn = 0;
    DrawConstants constants = constants_;
    constants.cascade = index;
    const GpuMesh* bound_mesh = nullptr;
    for (const Caster& caster : casters_) {
        if (!caster_in_cascade(cascade, caster.centre, caster.radius)) {
            continue;
        }
        if (drawn == 0) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, depth_only.handle());
        }
        const GpuMesh* mesh = meshes.get(draw_meshes_[caster.draw]);
        if (mesh != bound_mesh) {
            const VkBuffer vertex_buffer = mesh->vertices.handle();
            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertex_buffer, &offset);
            vkCmdBindIndexBuffer(cmd, mesh->indices.handle(), 0, VK_INDEX_TYPE_UINT32);
            bound_mesh = mesh;
        }
        constants.instance = caster.draw;
        depth_only.push(cmd, &constants, sizeof(constants));
        vkCmdDrawIndexed(cmd, mesh->index_count, 1, 0, 0, 0);
        ++drawn;
    }
    return drawn;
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
