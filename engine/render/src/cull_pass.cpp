#include "cull_pass.hpp"

#include <plato/core/profile.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <cstring>
#include <utility>

#include "rendering.hpp"

namespace plato::render {
namespace {

// The steps of cull.slang.
constexpr u32 step_only = 0;
constexpr u32 step_first = 1;
constexpr u32 step_again = 2;

/// Every device takes at least as many groups in a row.
constexpr u32 most_groups = 65535;

constexpr VkBufferUsageFlags shader_buffer =
    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

} // namespace

std::array<vec4, 6> view_planes(const mat4& clip_from_world, bool both_ends) noexcept {
    const mat4 rows = glm::transpose(clip_from_world);
    const vec4 everything(0.0F, 0.0F, 0.0F, 1.0F);
    std::array<vec4, 6> planes{rows[3] + rows[0], rows[3] - rows[0],
                               rows[3] + rows[1], rows[3] - rows[1],
                               rows[3] - rows[2], both_ends ? rows[2] : everything};
    for (vec4& plane : planes) {
        const f32 length = glm::length(vec3(plane));
        plane = length > 0.0F ? plane / length : everything;
    }
    return planes;
}

PyramidView pyramid_view(const Camera& camera, f32 aspect) noexcept {
    const mat4 projection = camera.projection(aspect);
    return {.position = camera.position,
            .rotation = mat3(camera.view_rotation()),
            .lens = vec3(projection[0][0], projection[1][1], projection[3][2])};
}

void ask_pyramid(GpuCullView& view, const PyramidView& seen, const dvec3& position,
                 VkExtent2D picture) noexcept {
    const vec3 between = seen.rotation * vec3(position - seen.position);
    const mat3 rows = glm::transpose(seen.rotation);
    view.eye_x = vec4(rows[0], between.x);
    view.eye_y = vec4(rows[1], between.y);
    view.eye_z = vec4(rows[2], between.z);
    view.lens = vec4(seen.lens, 0.0F);
    view.size = {picture.width, picture.height};
    view.flags |= cull_hidden;
}

Result<CullPass> CullPass::create(const rhi::Device& device, ShaderLibrary& shaders) {
    const auto shader = [&](const char* entry, const char* name) {
        return ComputeShader::create(device, shaders,
                                     {.shader = "cull",
                                      .entry = entry,
                                      .name = name,
                                      .push_constant_size = sizeof(CullConstants)});
    };
    auto cull = shader("cs_cull", "Culling");
    auto sum = shader("cs_sum", "Culling, sums");
    auto write = shader("cs_write", "Culling, draws");
    for (const auto* made : {&cull, &sum, &write}) {
        if (!*made) {
            return std::unexpected(made->error());
        }
    }
    auto pyramid = DepthPyramid::create(device, shaders);
    if (!pyramid) {
        return std::unexpected(std::move(pyramid.error()));
    }
    CullPass pass(device, std::move(*cull), std::move(*sum), std::move(*write),
                  std::move(*pyramid));
    auto counts =
        rhi::Buffer::create(device, {.name = "Cull counts",
                                     .size = counts_size,
                                     .usage = shader_buffer | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                              VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     .memory = rhi::MemoryUsage::GpuOnly});
    if (!counts) {
        return std::unexpected(std::move(counts.error()));
    }
    pass.counts_ = std::move(*counts);
    auto zeros = rhi::Buffer::create(device, {.name = "Cull counts, none",
                                              .size = counts_size,
                                              .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                              .memory = rhi::MemoryUsage::Upload});
    if (!zeros) {
        return std::unexpected(std::move(zeros.error()));
    }
    std::memset(zeros->mapped().data(), 0, counts_size);
    pass.zeros_ = std::move(*zeros);
    return pass;
}

Result<CullViews> CullPass::begin(const FrameView& view, VkExtent2D extent,
                                  const CascadeSet& cascades, rhi::DeletionQueue& deletions,
                                  u64 in_use_until) {
    twice_ = false;
    if (auto fits =
            pyramid_.resize(extent, cull_.pipeline().set_layouts()[0], deletions, in_use_until);
        !fits) {
        return std::unexpected(std::move(fits.error()));
    }
    const f32 aspect = static_cast<f32>(extent.width) / static_cast<f32>(extent.height);
    const Culling& culling = view.culling;
    CullViews result;
    GpuCullView camera{};
    camera.planes.fill(vec4(0.0F, 0.0F, 0.0F, 1.0F));
    if (culling.outside) {
        camera.planes =
            view_planes(view.camera.projection(aspect) * view.camera.view_rotation(), false);
    }
    if (culling.facing_away) {
        camera.flags |= cull_facing;
    }
    result.views[CullViews::first] = camera;
    result.views[CullViews::again] = camera;
    twice_ = culling.hidden;
    if (twice_) {
        if (pyramid_.filled()) {
            ask_pyramid(result.views[CullViews::first], seen_from_, view.camera.position,
                        pyramid_.picture());
        }
        seen_from_ = pyramid_view(view.camera, aspect);
        ask_pyramid(result.views[CullViews::again], seen_from_, view.camera.position, extent);
    }
    for (u32 c = 0; c < std::min(cascades.count, max_cascades); ++c) {
        result.views[CullViews::cascades + c].planes =
            view_planes(cascades.cascades[c].clip_from_world, true);
    }
    return result;
}

void CullPass::run(VkCommandBuffer cmd, std::span<const Task> tasks) const {
    const VkDeviceAddress base = draws_.device_address();
    const auto constants_of = [&](const Task& task) {
        const CullList& list = *task.list;
        const CullTarget& target = *task.target;
        return CullConstants{.view = input_.views + task.view * sizeof(GpuCullView),
                             .instances = input_.instances,
                             .meshes = input_.meshes,
                             .runs = list.runs,
                             .groups = list.groups,
                             .batches = list.batches,
                             .seen = base + target.seen,
                             .aside = base + aside_,
                             .before = base + target.before,
                             .draws = base + target.written.draws,
                             .drawn = base + target.written.numbers,
                             .counts =
                                 counts_.device_address() + task.counts * sizeof(GpuCullCounts),
                             .group_count = list.group_count,
                             .run_count = list.run_count,
                             .row = std::min(list.group_count, most_groups),
                             .step = task.step};
    };
    // All the tasks take a step before any takes the next: that needs only one barrier.
    const auto step = [&](const ComputeShader& shader, bool one_group) {
        shader.pipeline().bind_set(cmd, 0, pyramid_.reader());
        for (const Task& task : tasks) {
            if (task.list->group_count == 0) {
                continue;
            }
            const CullConstants constants = constants_of(task);
            const u32 row = one_group ? 1 : constants.row;
            const u32 rows = one_group ? 1 : (constants.group_count + row - 1) / row;
            shader.pipeline().dispatch(cmd, &constants, sizeof(constants), row, rows);
        }
    };
    step(cull_, false);
    compute_after_compute(cmd);
    step(sum_, true);
    compute_after_compute(cmd);
    step(write_, false);
}

Result<> CullPass::add_first(RenderGraph& graph, const CullInput& input, u32 cascades,
                             rhi::DeletionQueue& deletions, u64 in_use_until,
                             const SkinPass* skins) {
    input_ = input;
    skins_ = skins;
    twice_ = twice_ && input.opaque.group_count > 0;
    // Where everything goes.
    u64 size = 0;
    const auto add = [&size](u64 bytes) {
        return std::exchange(size, size + (bytes + 15) / 16 * 16);
    };
    const auto place = [&](CullTarget& target, const CullList& list) {
        target.written.draws =
            add(u64{list.group_count} * GpuCullGroup::slots * sizeof(VkDrawIndexedIndirectCommand));
        target.written.numbers = add(u64{list.batch_count} * sizeof(u32));
        target.seen = add(u64{list.group_count} * sizeof(uvec2));
        target.before = add((u64{list.group_count} + 1) * sizeof(u32));
    };
    place(first_, input.opaque);
    place(again_, input.opaque);
    place(blended_, input.blended);
    for (CullTarget& cascade : cascades_) {
        place(cascade, input.casters);
    }
    aside_ = add(u64{input.opaque.group_count} * sizeof(uvec2));
    if (draws_.size() < size) {
        auto grown = rhi::Buffer::create(
            *device_, {.name = "Mesh draws",
                       .size = std::max<u64>(size + size / 2, 64 * 1024),
                       .usage = shader_buffer | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                       .memory = rhi::MemoryUsage::GpuOnly});
        if (!grown) {
            return std::unexpected(std::move(grown.error()));
        }
        deletions.push(in_use_until,
                       [old = std::exchange(draws_, std::move(*grown))]() mutable { old = {}; });
        draws_state_ = {};
    }
    first_.written.buffer = again_.written.buffer = blended_.written.buffer = draws_.handle();
    for (CullTarget& cascade : cascades_) {
        cascade.written.buffer = draws_.handle();
    }
    draws_graph_ = graph.import_buffer("Mesh draws", draws_state_);
    counts_graph_ = graph.import_buffer("Cull counts", counts_state_);
    pyramid_graph_ = pyramid_.import(graph);

    graph.add_pass("Culling")
        .uses(counts_graph_, Use::CopyTarget, Before::Discard)
        .record([this](const PassContext& pass) {
            const VkBufferCopy all{.srcOffset = 0, .dstOffset = 0, .size = counts_size};
            vkCmdCopyBuffer(pass.cmd, zeros_.handle(), counts_.handle(), 1, &all);
        });
    RenderPass& culling = graph.add_pass("Culling")
                              .uses(draws_graph_, Use::ComputeWrite, Before::Discard)
                              .uses(counts_graph_, Use::ComputeWrite)
                              .uses(pyramid_graph_, Use::ComputeSampled);
    if (skins_ != nullptr) {
        skins_->read_by(culling, Use::ComputeRead);
    }
    culling.record([this, cascades](const PassContext& pass) {
        std::array<Task, max_cascades + 2> tasks{};
        u32 count = 0;
        for (u32 c = 0; c < std::min(cascades, max_cascades); ++c) {
            tasks[count++] = {.list = &input_.casters,
                              .target = &cascades_[c],
                              .view = CullViews::cascades + c,
                              .counts = CullViews::cascades + c,
                              .step = step_only};
        }
        tasks[count++] = {.list = &input_.opaque,
                          .target = &first_,
                          .view = CullViews::first,
                          .counts = CullViews::first,
                          .step = twice_ ? step_first : step_only};
        if (!twice_) {
            tasks[count++] = {.list = &input_.blended,
                              .target = &blended_,
                              .view = CullViews::first,
                              .counts = blended_counts,
                              .step = step_only};
        }
        run(pass.cmd, std::span<const Task>(tasks).first(count));
    });
    return {};
}

void CullPass::add_again(RenderGraph& graph, GraphImage depth) {
    pyramid_.add_to(graph, depth, pyramid_graph_);
    RenderPass& culling = graph.add_pass("Culling")
                              .uses(draws_graph_, Use::ComputeWrite)
                              .uses(counts_graph_, Use::ComputeWrite)
                              .uses(pyramid_graph_, Use::ComputeSampled);
    if (skins_ != nullptr) {
        skins_->read_by(culling, Use::ComputeRead);
    }
    culling.record([this](const PassContext& pass) {
        const std::array<Task, 2> tasks{Task{.list = &input_.opaque,
                                             .target = &again_,
                                             .view = CullViews::again,
                                             .counts = CullViews::again,
                                             .step = step_again},
                                        Task{.list = &input_.blended,
                                             .target = &blended_,
                                             .view = CullViews::again,
                                             .counts = blended_counts,
                                             .step = step_only}};
        run(pass.cmd, tasks);
    });
}

void CullPass::add_readback(RenderGraph& graph, CullReadback& readback) {
    if (!readback.buffer) {
        auto buffer = rhi::Buffer::create(*device_, {.name = "Cull counts, read back",
                                                     .size = counts_size,
                                                     .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                     .memory = rhi::MemoryUsage::Readback});
        if (!buffer) {
            return; // only the statistics lack them
        }
        readback.buffer = std::move(*buffer);
    }
    readback.pending = true;
    readback.state = {};
    const GraphBuffer copy = graph.import_buffer("Cull counts, read back", readback.state);
    graph.add_pass("Culling")
        .uses(counts_graph_, Use::CopySource)
        .uses(copy, Use::CopyTarget, Before::Discard)
        .record([this, &readback](const PassContext& pass) {
            const VkBufferCopy all{.srcOffset = 0, .dstOffset = 0, .size = counts_size};
            vkCmdCopyBuffer(pass.cmd, counts_.handle(), readback.buffer.handle(), 1, &all);
        });
    graph.finish(copy, Use::HostRead);
}

void CullPass::read(CullReadback& readback, RendererStats& stats) const {
    if (!readback.pending) {
        return;
    }
    readback.pending = false;
    std::array<GpuCullCounts, blended_counts + 1> counts{};
    std::memcpy(counts.data(), readback.buffer.mapped().data(), counts_size);
    stats.draws = 0;
    stats.triangles = 0;
    stats.outside = 0;
    stats.facing_away = 0;
    stats.hidden = 0;
    for (const u32 c : {CullViews::first, CullViews::again, blended_counts}) {
        stats.draws += counts[c].drawn;
        stats.triangles += counts[c].triangles;
        stats.outside += counts[c].outside;
        stats.facing_away += counts[c].facing_away;
        stats.hidden += counts[c].hidden;
    }
    stats.shadow_draws = 0;
    stats.shadow_triangles = 0;
    for (u32 c = 0; c < max_cascades; ++c) {
        stats.shadow_draws += counts[CullViews::cascades + c].drawn;
        stats.shadow_triangles += counts[CullViews::cascades + c].triangles;
    }
}

} // namespace plato::render
