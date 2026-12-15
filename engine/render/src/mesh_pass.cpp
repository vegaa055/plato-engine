#include "mesh_pass.hpp"

#include <cstddef>

namespace plato::render {

MeshConstants make_mesh_constants(const MeshInstance& instance, const Camera& camera,
                                  const mat4& projection) noexcept {
    // Position relative to the camera: subtracted in double, then small enough for float.
    const vec3 relative = to_camera_relative(instance.position, camera.position);
    const dmat3 rotation_scale =
        glm::mat3_cast(instance.orientation) * dmat3(glm::scale(dmat4(1.0), instance.scale));
    mat4 model{mat3(rotation_scale)};
    model[3] = vec4(relative, 1.0F);

    // Normals need the inverse transpose, or non-uniform scale bends them.
    const mat3 normal{glm::transpose(glm::inverse(rotation_scale))};
    return {.clip_from_object = projection * camera.view_rotation() * model,
            .normal_x = vec4(normal[0], 0.0F),
            .normal_y = vec4(normal[1], 0.0F),
            .normal_z = vec4(normal[2], 0.0F),
            .tint = vec4(instance.tint, 1.0F)};
}

Result<MeshPass> MeshPass::create(const rhi::Device& device, ShaderLibrary& shaders, VkFormat color,
                                  VkFormat depth) {
    auto pipeline =
        ShaderPipeline::create(device, shaders,
                               {.shader = "mesh",
                                .name = "Meshes",
                                .push_constant_size = sizeof(MeshConstants),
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
                                .depth_write = true,
                                .cull_mode = VK_CULL_MODE_BACK_BIT},
                               color, depth);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    return MeshPass(std::move(*pipeline));
}

MeshPassStats MeshPass::record(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view,
                               const MeshStore& meshes) const {
    MeshPassStats stats;
    if (view.meshes.empty()) {
        return stats;
    }
    const rhi::GraphicsPipeline& pipeline = pipeline_.pipeline();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    const f32 aspect = static_cast<f32>(extent.width) / static_cast<f32>(extent.height);
    const mat4 projection = view.camera.projection(aspect);

    const GpuMesh* bound = nullptr;
    for (const MeshInstance& instance : view.meshes) {
        const GpuMesh* mesh = meshes.get(instance.mesh);
        if (mesh == nullptr) {
            continue;
        }
        if (mesh != bound) {
            const VkBuffer vertex_buffer = mesh->vertices.handle();
            const VkDeviceSize offset = 0;
            vkCmdBindVertexBuffers(cmd, 0, 1, &vertex_buffer, &offset);
            vkCmdBindIndexBuffer(cmd, mesh->indices.handle(), 0, VK_INDEX_TYPE_UINT32);
            bound = mesh;
        }
        const MeshConstants constants = make_mesh_constants(instance, view.camera, projection);
        pipeline.push(cmd, &constants, sizeof(constants));
        vkCmdDrawIndexed(cmd, mesh->index_count, 1, 0, 0, 0);
        ++stats.draws;
        stats.triangles += mesh->index_count / 3;
    }
    return stats;
}

} // namespace plato::render
