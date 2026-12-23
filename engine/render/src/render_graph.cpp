#include "render_graph.hpp"

#include <plato/core/log.hpp>
#include <plato/core/profile.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <memory>
#include <utility>

#include "rendering.hpp"

namespace plato::render {

bool PassContext::bind_images(const rhi::GraphicsPipeline& pipeline,
                              std::span<const GraphImage> images, VkSampler sampler) const {
    if (sets == nullptr || pipeline.set_layouts().empty()) {
        PLATO_LOG_ERROR("A pass has no descriptor set for its images");
        return false;
    }
    const auto set = sets->allocate(pipeline.set_layouts()[0], "Pass images");
    if (!set) {
        PLATO_LOG_ERROR("A pass has no descriptor set for its images: {}", set.error());
        return false;
    }
    for (u32 i = 0; i < images.size(); ++i) {
        rhi::write_image(*device, *set, i, graph->view(images[i]), sampler,
                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    pipeline.bind_set(cmd, 0, *set);
    return true;
}

RenderPass& RenderPass::color(GraphImage image, const vec4& clear) {
    colors_.push_back({.image = image.index, .clear = clear, .load = false});
    return uses(image, Use::ColorAttachment, Before::Discard);
}

RenderPass& RenderPass::color(GraphImage image) {
    colors_.push_back({.image = image.index, .clear = std::nullopt, .load = true});
    return uses(image, Use::ColorAttachment);
}

RenderPass& RenderPass::covers(GraphImage image) {
    colors_.push_back({.image = image.index, .clear = std::nullopt, .load = false});
    return uses(image, Use::ColorAttachment, Before::Discard);
}

RenderPass& RenderPass::depth(GraphImage image, f32 clear) {
    depth_ = {.image = image.index, .clear = vec4(clear), .load = false};
    return uses(image, Use::DepthAttachment, Before::Discard);
}

RenderPass& RenderPass::depth(GraphImage image) {
    depth_ = {.image = image.index, .clear = std::nullopt, .load = true};
    return uses(image, Use::DepthAttachment);
}

RenderPass& RenderPass::uses(GraphImage image, Use use, Before before) {
    info_.uses.push_back({.resource = image.index, .use = use, .before = before});
    return *this;
}

RenderPass& RenderPass::uses(GraphBuffer buffer, Use use, Before before) {
    info_.uses.push_back({.resource = buffer.index, .use = use, .before = before});
    return *this;
}

RenderPass& RenderPass::keep() {
    info_.keep = true;
    return *this;
}

RenderPass& RenderPass::untimed() {
    timed_ = false;
    return *this;
}

RenderPass& RenderPass::record(Record record) {
    record_ = std::move(record);
    return *this;
}

void RenderGraph::begin() {
    resources_.clear();
    passes_.clear();
    last_uses_ = {.name = "After the frame", .uses = {}, .keep = true};
}

GraphImage RenderGraph::import_image(const ImportedImage& image, AccessState& state) {
    resources_.push_back(
        {.info = {.name = image.name, .image = true, .transient = false, .aspect = image.aspect},
         .image = image.image,
         .view = image.view,
         .extent = image.extent,
         .format = VK_FORMAT_UNDEFINED,
         .state = &state});
    return {static_cast<u32>(resources_.size() - 1)};
}

GraphImage RenderGraph::import_image(std::string_view name, const rhi::Image& image,
                                     AccessState& state) {
    return import_image({.name = name,
                         .image = image.handle(),
                         .view = image.view(),
                         .extent = image.extent(),
                         .aspect = image.aspect()},
                        state);
}

GraphBuffer RenderGraph::import_buffer(std::string_view name, AccessState& state) {
    Resource& added = resources_.emplace_back();
    added.info = {.name = name, .image = false, .transient = false, .aspect = 0};
    added.state = &state;
    return {static_cast<u32>(resources_.size() - 1)};
}

GraphImage RenderGraph::create_image(const TransientImage& image) {
    Resource& added = resources_.emplace_back();
    added.info = {.name = image.name, .image = true, .transient = true, .aspect = image.aspect};
    added.extent = image.extent;
    added.format = image.format;
    return {static_cast<u32>(resources_.size() - 1)};
}

RenderPass& RenderGraph::add_pass(std::string_view name) {
    RenderPass& pass = passes_.emplace_back();
    pass.info_.name = name;
    return pass;
}

void RenderGraph::finish(GraphImage image, Use use) {
    last_uses_.uses.push_back({.resource = image.index, .use = use, .before = Before::Keep});
}

void RenderGraph::finish(GraphBuffer buffer, Use use) {
    last_uses_.uses.push_back({.resource = buffer.index, .use = use, .before = Before::Keep});
}

Result<> RenderGraph::check_attachments(std::span<const PassInfo> passes) const {
    for (usize p = 0; p < passes_.size(); ++p) {
        const RenderPass& pass = passes_[p];
        std::optional<VkExtent2D> extent;
        const auto same = [&](u32 image) {
            const VkExtent2D size = resources_[image].extent;
            const VkExtent2D first = extent.value_or(size);
            extent = first;
            return size.width == first.width && size.height == first.height;
        };
        bool agree = pass.depth_.image == ~0U || same(pass.depth_.image);
        for (const RenderPass::Attachment& color : pass.colors_) {
            agree = same(color.image) && agree;
        }
        if (!agree) {
            return fail(ErrorCode::InvalidArgument,
                        "render pass '{}' draws into images of different sizes", passes[p].name);
        }
    }
    return {};
}

bool RenderGraph::fit(std::span<const Lifetime> lives, std::span<const VkImageUsageFlags> usages,
                      std::vector<u32>& block_of) {
    std::vector<u32> taken(kept_.images.size(), ~0U); // by which resource
    for (u32 r = 0; r < resources_.size(); ++r) {
        Resource& resource = resources_[r];
        if (!resource.info.transient || !lives[r].used()) {
            continue;
        }
        usize found = kept_.images.size();
        for (usize k = 0; k < kept_.images.size() && found == kept_.images.size(); ++k) {
            const Kept& kept = kept_.images[k];
            if (taken[k] == ~0U && kept.name == resource.info.name &&
                kept.extent.width == resource.extent.width &&
                kept.extent.height == resource.extent.height && kept.format == resource.format &&
                kept.image.aspect() == resource.info.aspect && (usages[r] & ~kept.usage) == 0) {
                found = k;
            }
        }
        if (found == kept_.images.size()) {
            return false;
        }
        const Kept& kept = kept_.images[found];
        // Its turn must not be another's, in this frame's order of passes.
        for (usize k = 0; k < kept_.images.size(); ++k) {
            if (taken[k] != ~0U && kept_.images[k].block == kept.block &&
                lives[taken[k]].overlaps(lives[r])) {
                return false;
            }
        }
        taken[found] = r;
        block_of[r] = kept.block;
        resource.image = kept.image.handle();
        resource.view = kept.image.view();
    }
    return true;
}

Result<> RenderGraph::make_images(std::span<const Lifetime> lives,
                                  std::span<const VkImageUsageFlags> usages) {
    PLATO_PROFILE_ZONE("RenderGraph::make_images");
    std::vector<u32> wanted;
    std::vector<rhi::ImageDesc> descs;
    std::vector<MemoryNeed> needs;
    u64 unshared = 0;
    for (u32 r = 0; r < resources_.size(); ++r) {
        const Resource& resource = resources_[r];
        if (!resource.info.transient || !lives[r].used()) {
            continue;
        }
        const rhi::ImageDesc desc{.name = resource.info.name,
                                  .extent = resource.extent,
                                  .format = resource.format,
                                  .usage = usages[r],
                                  .aspect = resource.info.aspect};
        const auto need = rhi::Image::memory_needs(*device_, desc);
        if (!need) {
            return std::unexpected(need.error());
        }
        wanted.push_back(r);
        descs.push_back(desc);
        needs.push_back({.size = need->size,
                         .alignment = need->alignment,
                         .type_bits = need->memoryTypeBits,
                         .life = lives[r]});
        unshared += need->size;
    }
    const MemoryPlan plan = share_memory(needs);

    TransientImages made;
    std::vector<BlockUse> blocks(plan.blocks.size());
    made.memory.resize(plan.blocks.size());
    u64 bytes = 0;
    for (u32 b = 0; b < plan.blocks.size(); ++b) {
        const MemoryBlock& block = plan.blocks[b];
        bytes += block.size;
        blocks[b].shared = std::ranges::count(plan.block_of, b) > 1;
        if (!blocks[b].shared) {
            continue; // an image alone gets memory of its own, as the driver likes it best
        }
        auto memory = rhi::ImageMemory::create(
            *device_, "Transient images",
            {.size = block.size, .alignment = block.alignment, .memoryTypeBits = block.type_bits});
        if (!memory) {
            return std::unexpected(memory.error());
        }
        made.memory[b] = std::move(*memory);
    }
    for (usize i = 0; i < wanted.size(); ++i) {
        const u32 b = plan.block_of[i];
        auto image = blocks[b].shared ? rhi::Image::create_in(*device_, descs[i], made.memory[b])
                                      : rhi::Image::create(*device_, descs[i]);
        if (!image) {
            return std::unexpected(image.error());
        }
        made.images.push_back({.name = std::string(descs[i].name),
                               .extent = descs[i].extent,
                               .format = descs[i].format,
                               .usage = descs[i].usage,
                               .block = b,
                               .image = std::move(*image)});
    }
    kept_ = std::move(made);
    blocks_ = std::move(blocks);
    stats_.transient_images = static_cast<u32>(kept_.images.size());
    stats_.transient_bytes = bytes;
    stats_.unshared_bytes = unshared;
    ++stats_.rebuilds;
    return {};
}

Result<> RenderGraph::execute(VkCommandBuffer cmd, rhi::GpuProfiler* profiler,
                              rhi::DeletionQueue& deletions, u64 in_use_until,
                              rhi::DescriptorPool* sets) {
    PLATO_PROFILE_ZONE("RenderGraph::execute");
    // The plan.
    std::vector<PassInfo> passes;
    passes.reserve(passes_.size() + 1);
    for (const RenderPass& pass : passes_) {
        passes.push_back(pass.info_);
    }
    passes.push_back(last_uses_);
    std::vector<ResourceInfo> infos;
    std::vector<AccessState> states;
    infos.reserve(resources_.size());
    states.reserve(resources_.size());
    for (const Resource& resource : resources_) {
        infos.push_back(resource.info);
        states.push_back(resource.state != nullptr ? *resource.state : AccessState{});
    }
    const auto runs = passes_to_run(passes, infos);
    if (!runs) {
        return std::unexpected(runs.error());
    }
    if (auto checked = check_attachments(passes); !checked) {
        return checked;
    }
    const std::vector<Lifetime> lives = lifetimes(passes, *runs, resources_.size());

    // The transient images. Their usage counts every pass, dropped ones too, so that a pass
    // that comes and goes does not make them anew.
    std::vector<VkImageUsageFlags> usages(resources_.size(), 0);
    for (const PassInfo& pass : passes) {
        for (const PlannedUse& use : pass.uses) {
            usages[use.resource] |= image_usage_of(use.use);
        }
    }
    std::vector<u32> block_of(resources_.size(), 0);
    if (!fit(lives, usages, block_of)) {
        TransientImages old = std::exchange(kept_, {});
        if (!old.images.empty()) {
            deletions.push(in_use_until, [old = std::move(old)]() mutable {
                const TransientImages gone = std::move(old); // the images, then their memory
            });
        }
        if (auto made = make_images(lives, usages); !made) {
            return made;
        }
        if (!fit(lives, usages, block_of)) {
            return fail(ErrorCode::Unknown, "the render graph's new images do not fit it");
        }
    }

    // The frame.
    const std::vector<Barriers> barriers =
        plan_barriers(passes, *runs, infos, states, block_of, blocks_);
    stats_.passes = 0;
    stats_.dropped = 0;
    stats_.barriers = 0;
    for (u32 p = 0; p < passes_.size(); ++p) {
        if (!(*runs)[p]) {
            ++stats_.dropped;
            continue;
        }
        ++stats_.passes;
        RenderPass& pass = passes_[p];
        const rhi::GpuScope scope(*device_, pass.timed_ ? profiler : nullptr, cmd, pass.info_.name);
        record_barriers(cmd, barriers[p]);
        const bool attached = !pass.colors_.empty() || pass.depth_.image != ~0U;
        PassContext context{.cmd = cmd,
                            .extent = {},
                            .graph = this,
                            .device = device_,
                            .profiler = profiler,
                            .sets = sets};
        if (attached) {
            context.extent =
                resources_[pass.colors_.empty() ? pass.depth_.image : pass.colors_[0].image].extent;
            begin_attachments(cmd, pass, context.extent, p, lives);
        }
        if (pass.record_) {
            pass.record_(context);
        }
        if (attached) {
            vkCmdEndRendering(cmd);
        }
    }
    record_barriers(cmd, barriers.back());
    for (usize r = 0; r < resources_.size(); ++r) {
        if (resources_[r].state != nullptr) {
            *resources_[r].state = states[r];
        }
    }
    return {};
}

void RenderGraph::record_barriers(VkCommandBuffer cmd, const Barriers& barriers) {
    if (barriers.empty()) {
        return;
    }
    std::vector<VkImageMemoryBarrier2> images;
    images.reserve(barriers.images.size());
    for (const ImageBarrier& barrier : barriers.images) {
        const Resource& resource = resources_[barrier.resource];
        VkImageMemoryBarrier2 image{};
        image.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
        image.srcStageMask = barrier.from_stages;
        image.srcAccessMask = barrier.from_access;
        image.dstStageMask = barrier.to_stages;
        image.dstAccessMask = barrier.to_access;
        image.oldLayout = barrier.from_layout;
        image.newLayout = barrier.to_layout;
        image.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        image.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        image.image = resource.image;
        image.subresourceRange = {.aspectMask = resource.info.aspect,
                                  .baseMipLevel = 0,
                                  .levelCount = VK_REMAINING_MIP_LEVELS,
                                  .baseArrayLayer = 0,
                                  .layerCount = VK_REMAINING_ARRAY_LAYERS};
        images.push_back(image);
    }
    VkMemoryBarrier2 memory{};
    memory.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    memory.srcStageMask = barriers.from_stages;
    memory.srcAccessMask = barriers.from_access;
    memory.dstStageMask = barriers.to_stages;
    memory.dstAccessMask = barriers.to_access;

    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.imageMemoryBarrierCount = static_cast<u32>(images.size());
    dependency.pImageMemoryBarriers = images.data();
    dependency.memoryBarrierCount = barriers.memory() ? 1 : 0;
    dependency.pMemoryBarriers = &memory;
    vkCmdPipelineBarrier2(cmd, &dependency);
    stats_.barriers += dependency.imageMemoryBarrierCount + dependency.memoryBarrierCount;
}

void RenderGraph::begin_attachments(VkCommandBuffer cmd, const RenderPass& pass, VkExtent2D extent,
                                    u32 index, std::span<const Lifetime> lives) const {
    const auto attachment = [&](const RenderPass::Attachment& from, VkImageLayout layout) {
        const Resource& resource = resources_[from.image];
        VkRenderingAttachmentInfo info{};
        info.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        info.imageView = resource.view;
        info.imageLayout = layout;
        info.loadOp = from.clear  ? VK_ATTACHMENT_LOAD_OP_CLEAR
                      : from.load ? VK_ATTACHMENT_LOAD_OP_LOAD
                                  : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        info.storeOp = resource.info.transient && lives[from.image].last == index
                           ? VK_ATTACHMENT_STORE_OP_DONT_CARE
                           : VK_ATTACHMENT_STORE_OP_STORE;
        return info;
    };
    std::vector<VkRenderingAttachmentInfo> colors;
    colors.reserve(pass.colors_.size());
    for (const RenderPass::Attachment& color : pass.colors_) {
        colors.push_back(attachment(color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL));
        const vec4 clear = color.clear.value_or(vec4(0.0F));
        colors.back().clearValue.color = {{clear.r, clear.g, clear.b, clear.a}};
    }
    VkRenderingAttachmentInfo depth{};
    const bool has_depth = pass.depth_.image != ~0U;
    if (has_depth) {
        depth = attachment(pass.depth_, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        depth.clearValue.depthStencil = {.depth = pass.depth_.clear.value_or(vec4(0.0F)).x,
                                         .stencil = 0};
    }
    begin_rendering(cmd, extent, colors, has_depth ? &depth : nullptr);
}

} // namespace plato::render
