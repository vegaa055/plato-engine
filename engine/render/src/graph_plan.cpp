#include "graph_plan.hpp"

#include <algorithm>
#include <numeric>
#include <utility>

namespace plato::render {

namespace {

constexpr VkPipelineStageFlags2 depth_stages =
    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;

constexpr VkAccessFlags2 write_accesses =
    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
    VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;

bool for_images(Use use) noexcept {
    switch (use) {
    case Use::ColorAttachment:
    case Use::DepthAttachment:
    case Use::DepthTested:
    case Use::FragmentSampled:
    case Use::ComputeSampled:
    case Use::ComputeImage:
    case Use::Presented:
    case Use::CopySource:
    case Use::CopyTarget: return true;
    default: return false;
    }
}

bool for_buffers(Use use) noexcept {
    return !for_images(use) || use == Use::CopySource || use == Use::CopyTarget;
}

/// The reads of `resource` from pass `from` on, up to the first use that is a write or needs
/// another layout: one barrier serves them all.
Access reads_ahead(std::span<const PassInfo> passes, const std::vector<bool>& runs, usize from,
                   u32 resource, VkImageAspectFlags aspect, Access reads) {
    for (usize p = from; p < passes.size(); ++p) {
        if (!runs[p]) {
            continue;
        }
        for (const PlannedUse& use : passes[p].uses) {
            if (use.resource != resource) {
                continue;
            }
            const Access next = access_of(use.use, aspect);
            if (next.writes || next.layout != reads.layout) {
                return reads;
            }
            reads.stages |= next.stages;
            reads.access |= next.access;
        }
    }
    return reads;
}

} // namespace

std::string_view to_string(Use use) noexcept {
    switch (use) {
    case Use::ColorAttachment: return "colour attachment";
    case Use::DepthAttachment: return "depth attachment";
    case Use::DepthTested: return "depth tested";
    case Use::FragmentSampled: return "sampled by fragments";
    case Use::ComputeSampled: return "sampled by compute";
    case Use::ComputeImage: return "written by compute";
    case Use::Presented: return "presented";
    case Use::CopySource: return "copied from";
    case Use::CopyTarget: return "copied to";
    case Use::VertexRead: return "vertex data";
    case Use::FragmentRead: return "read by fragments";
    case Use::ComputeRead: return "read by compute";
    case Use::ComputeWrite: return "written by compute";
    case Use::IndirectRead: return "indirect draws";
    case Use::BuildRead: return "read by builds";
    case Use::BuildWrite: return "built";
    case Use::FragmentTraced: return "traced by fragments";
    case Use::HostRead: return "read by the CPU";
    }
    return "?";
}

Access access_of(Use use, VkImageAspectFlags aspect) noexcept {
    const VkImageLayout sampled = (aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0
                                      ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL
                                      : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    switch (use) {
    case Use::ColorAttachment:
        return {.stages = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                .access =
                    VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                .layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                .writes = true};
    case Use::DepthAttachment:
        return {.stages = depth_stages,
                .access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                          VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                .layout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                .writes = true};
    case Use::DepthTested:
        return {.stages = depth_stages,
                .access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
                .layout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                .writes = false};
    case Use::FragmentSampled:
        return {.stages = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                .access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                .layout = sampled,
                .writes = false};
    case Use::ComputeSampled:
        return {.stages = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                .access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                .layout = sampled,
                .writes = false};
    case Use::ComputeImage:
        return {.stages = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                .access =
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                .layout = VK_IMAGE_LAYOUT_GENERAL,
                .writes = true};
    case Use::Presented:
        // The semaphore that presenting waits for does the rest.
        return {.stages = VK_PIPELINE_STAGE_2_NONE,
                .access = VK_ACCESS_2_NONE,
                .layout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                .writes = false};
    case Use::CopySource:
        return {.stages = VK_PIPELINE_STAGE_2_COPY_BIT,
                .access = VK_ACCESS_2_TRANSFER_READ_BIT,
                .layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                .writes = false};
    case Use::CopyTarget:
        return {.stages = VK_PIPELINE_STAGE_2_COPY_BIT,
                .access = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                .layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                .writes = true};
    case Use::VertexRead:
        return {.stages =
                    VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT,
                .access = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT |
                          VK_ACCESS_2_SHADER_STORAGE_READ_BIT};
    case Use::FragmentRead:
        return {.stages = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                .access = VK_ACCESS_2_SHADER_STORAGE_READ_BIT};
    case Use::ComputeRead:
        return {.stages = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                .access = VK_ACCESS_2_SHADER_STORAGE_READ_BIT};
    case Use::ComputeWrite:
        return {.stages = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                .access =
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                .layout = VK_IMAGE_LAYOUT_UNDEFINED,
                .writes = true};
    case Use::IndirectRead:
        return {.stages = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                .access = VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT};
    case Use::BuildRead:
        return {.stages = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                .access = VK_ACCESS_2_SHADER_READ_BIT};
    case Use::BuildWrite:
        return {.stages = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                .access = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                          VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                .layout = VK_IMAGE_LAYOUT_UNDEFINED,
                .writes = true};
    case Use::FragmentTraced:
        return {.stages = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                .access = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR};
    case Use::HostRead:
        return {.stages = VK_PIPELINE_STAGE_2_HOST_BIT, .access = VK_ACCESS_2_HOST_READ_BIT};
    }
    return {};
}

VkImageUsageFlags image_usage_of(Use use) noexcept {
    switch (use) {
    case Use::ColorAttachment: return VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    case Use::DepthAttachment:
    case Use::DepthTested: return VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    case Use::FragmentSampled:
    case Use::ComputeSampled: return VK_IMAGE_USAGE_SAMPLED_BIT;
    case Use::ComputeImage: return VK_IMAGE_USAGE_STORAGE_BIT;
    case Use::CopySource: return VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    case Use::CopyTarget: return VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    default: return 0;
    }
}

Result<std::vector<bool>> passes_to_run(std::span<const PassInfo> passes,
                                        std::span<const ResourceInfo> resources) {
    // In order: does each use make sense?
    std::vector<bool> filled(resources.size(), false);   // something is in it
    std::vector<bool> finished(resources.size(), false); // had its last use
    for (const PassInfo& pass : passes) {
        for (usize u = 0; u < pass.uses.size(); ++u) {
            const PlannedUse& use = pass.uses[u];
            if (use.resource >= resources.size()) {
                return fail(ErrorCode::InvalidArgument,
                            "render pass '{}' uses something that is "
                            "not in this frame's graph",
                            pass.name);
            }
            const ResourceInfo& resource = resources[use.resource];
            const Access access = access_of(use.use, resource.aspect);
            const auto wrong = [&](std::string_view why) {
                return fail(ErrorCode::InvalidArgument, "render pass '{}', '{}' {}: {}", pass.name,
                            resource.name, to_string(use.use), why);
            };
            if (resource.image ? !for_images(use.use) : !for_buffers(use.use)) {
                return wrong(resource.image ? "only a buffer can be" : "only an image can be");
            }
            if (finished[use.resource]) {
                return wrong("it had its last use before");
            }
            if (!access.writes && use.before == Before::Discard) {
                return wrong("a read cannot discard what it reads");
            }
            if (resource.transient && use.before == Before::Keep && !filled[use.resource]) {
                return wrong("no pass before has put anything in it");
            }
            for (usize other = 0; other < u; ++other) {
                if (pass.uses[other].resource != use.resource) {
                    continue;
                }
                const Access also = access_of(pass.uses[other].use, resource.aspect);
                if (access.writes || also.writes || access.layout != also.layout) {
                    return wrong("the same pass uses it in another way");
                }
            }
        }
        for (const PlannedUse& use : pass.uses) {
            const Access access = access_of(use.use, resources[use.resource].aspect);
            filled[use.resource] = filled[use.resource] || access.writes;
            finished[use.resource] = use.use == Use::Presented || use.use == Use::HostRead;
        }
    }

    // Backwards: a pass runs if it is kept, or writes something wanted after it.
    std::vector<bool> wanted(resources.size());
    for (usize r = 0; r < resources.size(); ++r) {
        wanted[r] = !resources[r].transient;
    }
    std::vector<bool> runs(passes.size(), false);
    for (usize p = passes.size(); p-- > 0;) {
        const PassInfo& pass = passes[p];
        runs[p] = pass.keep || std::ranges::any_of(pass.uses, [&](const PlannedUse& use) {
                      return wanted[use.resource] &&
                             access_of(use.use, resources[use.resource].aspect).writes;
                  });
        if (!runs[p]) {
            continue;
        }
        for (const PlannedUse& use : pass.uses) {
            // What it replaces, nobody before needs to have written; what it reads, somebody
            // does. An imported resource may also be wanted by whoever reads it next frame.
            wanted[use.resource] = use.before == Before::Keep || !resources[use.resource].transient;
        }
    }
    return runs;
}

std::vector<Lifetime> lifetimes(std::span<const PassInfo> passes, const std::vector<bool>& runs,
                                usize resources) {
    std::vector<Lifetime> result(resources);
    for (usize p = 0; p < passes.size(); ++p) {
        if (!runs[p]) {
            continue;
        }
        for (const PlannedUse& use : passes[p].uses) {
            Lifetime& life = result[use.resource];
            life.first = std::min(life.first, static_cast<u32>(p));
            life.last = static_cast<u32>(p);
        }
    }
    return result;
}

MemoryPlan share_memory(std::span<const MemoryNeed> needs) {
    // The largest first: what then fits in a block never makes it larger.
    std::vector<usize> order(needs.size());
    std::iota(order.begin(), order.end(), usize{0});
    std::ranges::stable_sort(order, std::ranges::greater{}, [&](usize i) { return needs[i].size; });
    MemoryPlan plan;
    plan.block_of.assign(needs.size(), 0);
    std::vector<std::vector<usize>> tenants;
    for (const usize i : order) {
        const MemoryNeed& need = needs[i];
        usize b = 0;
        for (; b < plan.blocks.size(); ++b) {
            const bool free = std::ranges::none_of(
                tenants[b], [&](usize other) { return needs[other].life.overlaps(need.life); });
            if (free && (plan.blocks[b].type_bits & need.type_bits) != 0) {
                break;
            }
        }
        if (b == plan.blocks.size()) {
            plan.blocks.push_back({});
            tenants.emplace_back();
        }
        MemoryBlock& block = plan.blocks[b];
        block.size = std::max(block.size, need.size);
        block.alignment = std::max(block.alignment, need.alignment);
        block.type_bits &= need.type_bits;
        tenants[b].push_back(i);
        plan.block_of[i] = static_cast<u32>(b);
    }
    return plan;
}

std::vector<Barriers> plan_barriers(std::span<const PassInfo> passes, const std::vector<bool>& runs,
                                    std::span<const ResourceInfo> resources,
                                    std::span<AccessState> states, std::span<const u32> block_of,
                                    std::span<BlockUse> blocks) {
    const std::vector<Lifetime> lives = lifetimes(passes, runs, resources.size());
    std::vector<Barriers> result(passes.size());
    for (usize p = 0; p < passes.size(); ++p) {
        if (!runs[p]) {
            continue;
        }
        Barriers& barriers = result[p];
        const auto wait_for_memory = [&](VkPipelineStageFlags2 from, VkAccessFlags2 written,
                                         const Access& to) {
            barriers.from_stages |= from;
            barriers.from_access |= written;
            barriers.to_stages |= to.stages;
            barriers.to_access |= to.access;
        };
        for (const PlannedUse& use : passes[p].uses) {
            const u32 r = use.resource;
            const ResourceInfo& resource = resources[r];
            AccessState& state = states[r];
            Access access = access_of(use.use, resource.aspect);
            const bool arrives = resource.transient && lives[r].first == p;
            if (arrives) {
                // It waits for whatever was last in its memory, and starts with nothing.
                const BlockUse& block = blocks[block_of[r]];
                state = block.state;
                state.layout = VK_IMAGE_LAYOUT_UNDEFINED;
            }
            const VkPipelineStageFlags2 before = state.write_stages | state.read_stages;
            const bool relaid = resource.image && access.layout != state.layout;

            if (!access.writes) {
                const bool seen = (access.stages & ~state.read_stages) == 0 &&
                                  (access.access & ~state.read_access) == 0;
                if (seen && !relaid) {
                    continue;
                }
                access = reads_ahead(passes, runs, p, r, resource.aspect, access);
            }
            if (access.writes || relaid) {
                if (resource.image) {
                    barriers.images.push_back({.resource = r,
                                               .from_stages = before,
                                               .from_access = state.write_access,
                                               .to_stages = access.stages,
                                               .to_access = access.access,
                                               .from_layout = use.before == Before::Discard
                                                                  ? VK_IMAGE_LAYOUT_UNDEFINED
                                                                  : state.layout,
                                               .to_layout = access.layout});
                }
                // An image's barrier flushes what was written through that image only: what
                // another one wrote to the same memory takes one for the memory.
                const bool other_image = arrives && blocks[block_of[r]].shared;
                if (before != VK_PIPELINE_STAGE_2_NONE && (!resource.image || other_image)) {
                    wait_for_memory(before, state.write_access, access);
                }
                state = {.layout = access.layout,
                         .write_stages = access.stages,
                         .write_access = access.access & write_accesses};
                if (!access.writes) {
                    state.read_stages = access.stages;
                    state.read_access = access.access;
                }
                continue;
            }
            // Another kind of read: it waits for the write, not for the other reads. Together
            // with those, so that every stage noted sees it by every access noted.
            access.stages |= state.read_stages;
            access.access |= state.read_access;
            if (state.write_stages != VK_PIPELINE_STAGE_2_NONE) {
                if (resource.image) {
                    barriers.images.push_back({.resource = r,
                                               .from_stages = state.write_stages,
                                               .from_access = state.write_access,
                                               .to_stages = access.stages,
                                               .to_access = access.access,
                                               .from_layout = state.layout,
                                               .to_layout = state.layout});
                } else {
                    wait_for_memory(state.write_stages, state.write_access, access);
                }
            }
            state.read_stages = access.stages;
            state.read_access = access.access;
        }
        for (const PlannedUse& use : passes[p].uses) {
            if (resources[use.resource].transient && lives[use.resource].last == p) {
                blocks[block_of[use.resource]].state = states[use.resource];
            }
        }
    }
    return result;
}

} // namespace plato::render
