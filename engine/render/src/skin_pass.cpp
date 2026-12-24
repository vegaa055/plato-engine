#include "skin_pass.hpp"

#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <utility>

#include "rendering.hpp"

namespace plato::render {

GpuJoint make_joint(const mat4& matrix) noexcept {
    const mat4 rows = glm::transpose(matrix);
    return {.rows = {rows[0], rows[1], rows[2]}};
}

Result<SkinPass> SkinPass::create(const rhi::Device& device, ShaderLibrary& shaders) {
    const auto shader = [&](const char* entry, const char* name) {
        return ComputeShader::create(device, shaders,
                                     {.shader = "skin",
                                      .entry = entry,
                                      .name = name,
                                      .push_constant_size = sizeof(SkinConstants)});
    };
    auto vertices = shader("cs_vertices", "Skinning");
    if (!vertices) {
        return std::unexpected(std::move(vertices.error()));
    }
    auto meshlets = shader("cs_meshlets", "Skinning, meshlets");
    if (!meshlets) {
        return std::unexpected(std::move(meshlets.error()));
    }
    return SkinPass(device, std::move(*vertices), std::move(*meshlets));
}

void SkinPass::begin(rhi::DeletionQueue& deletions, u64 in_use_until) noexcept {
    jobs_.clear();
    deletions_ = &deletions;
    in_use_until_ = in_use_until;
}

Result<VkDeviceAddress> SkinPass::reserve(u64 size) {
    if (moved_.size() < size) {
        const VkBufferUsageFlags rays = device_->build_input_usage();
        auto grown = rhi::Buffer::create(*device_,
                                         {.name = "Moved vertices",
                                          .size = std::max<u64>(size + size / 2, 64 * 1024),
                                          .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                   VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | rays,
                                          .memory = rhi::MemoryUsage::GpuOnly});
        if (!grown) {
            return std::unexpected(std::move(grown.error()));
        }
        deletions_->push(in_use_until_,
                         [old = std::exchange(moved_, std::move(*grown))]() mutable { old = {}; });
        state_ = {};
    }
    return moved_.device_address();
}

void SkinPass::add_to(RenderGraph& graph) {
    if (jobs_.empty()) {
        return;
    }
    graph_ = graph.import_buffer("Moved vertices", state_);
    graph.add_pass("Skinning")
        .uses(graph_, Use::ComputeWrite, Before::Discard)
        .record([this](const PassContext& pass) {
            for (const SkinConstants& job : jobs_) {
                vertices_.pipeline().dispatch(pass.cmd, &job, sizeof(job),
                                              (job.vertex_count + 63) / 64);
            }
            compute_after_compute(pass.cmd);
            for (const SkinConstants& job : jobs_) {
                meshlets_.pipeline().dispatch(pass.cmd, &job, sizeof(job),
                                              (job.meshlet_count + 15) / 16);
            }
        });
}

void SkinPass::read_by(RenderPass& pass, Use use) const {
    if (!jobs_.empty()) {
        pass.uses(graph_, use);
    }
}

} // namespace plato::render
