#include "depth_pyramid.hpp"

#include <plato/core/log.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <utility>

#include "rendering.hpp"

namespace plato::render {
namespace {

constexpr u32 group_size = 8; // cs_reduce

VkExtent2D mip_size(VkExtent2D size, u32 mip) {
    return {.width = std::max(size.width >> mip, 1U), .height = std::max(size.height >> mip, 1U)};
}

} // namespace

VkExtent2D pyramid_size(VkExtent2D picture) noexcept {
    const auto half = [](u32 side) { return std::max(std::bit_ceil(side) / 2, 1U); };
    return {.width = half(picture.width), .height = half(picture.height)};
}

u32 pyramid_mips(VkExtent2D size) noexcept {
    return static_cast<u32>(std::bit_width(std::max({size.width, size.height, 1U})));
}

Result<DepthPyramid> DepthPyramid::create(const rhi::Device& device, ShaderLibrary& shaders) {
    auto reduce = ComputeShader::create(device, shaders,
                                        {.shader = "depth_pyramid",
                                         .entry = "cs_reduce",
                                         .name = "Depth pyramid",
                                         .push_constant_size = sizeof(PyramidConstants)});
    if (!reduce) {
        return std::unexpected(std::move(reduce.error()));
    }
    DepthPyramid pyramid(device, std::move(*reduce));
    auto sampler =
        rhi::Sampler::create(device, {.name = "Depth pyramid", .filter = VK_FILTER_NEAREST});
    if (!sampler) {
        return std::unexpected(std::move(sampler.error()));
    }
    pyramid.sampler_ = std::move(*sampler);
    return pyramid;
}

Result<> DepthPyramid::resize(VkExtent2D picture, VkDescriptorSetLayout reader,
                              rhi::DeletionQueue& deletions, u64 in_use_until) {
    if (kept_.image.handle() != VK_NULL_HANDLE && picture_.width == picture.width &&
        picture_.height == picture.height) {
        return {};
    }
    const VkExtent2D size = pyramid_size(picture);
    Kept kept;
    auto image = rhi::Image::create(
        *device_, {.name = "Depth pyramid",
                   .extent = size,
                   .format = VK_FORMAT_R32_SFLOAT,
                   .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                   .mips = std::min(pyramid_mips(size), max_mips)});
    if (!image) {
        return std::unexpected(std::move(image.error()));
    }
    kept.image = std::move(*image);
    const std::array<VkDescriptorPoolSize, 2> sizes{
        VkDescriptorPoolSize{.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                             .descriptorCount = 1},
        VkDescriptorPoolSize{.type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                             .descriptorCount = max_mips}};
    auto pool = rhi::DescriptorPool::create(*device_, "Depth pyramid sets", 2, sizes);
    if (!pool) {
        return std::unexpected(std::move(pool.error()));
    }
    kept.pool = std::move(*pool);
    const auto read = kept.pool.allocate(reader, "Depth pyramid, read");
    if (!read) {
        return std::unexpected(read.error());
    }
    kept.reader = *read;
    rhi::write_image(*device_, kept.reader, 0, kept.image.view(), sampler_.handle(),
                     access_of(Use::ComputeSampled, VK_IMAGE_ASPECT_COLOR_BIT).layout);
    const auto written =
        kept.pool.allocate(reduce_.pipeline().set_layouts()[1], "Depth pyramid, written");
    if (!written) {
        return std::unexpected(written.error());
    }
    kept.mips = *written;
    for (u32 i = 0; i < max_mips; ++i) {
        rhi::write_storage_image(*device_, kept.mips, 0, i,
                                 kept.image.layer_view(0, std::min(i, kept.image.mips() - 1)));
    }

    deletions.push(in_use_until,
                   [old = std::exchange(kept_, std::move(kept))]() mutable { old = {}; });
    state_ = {};
    picture_ = picture;
    filled_ = false;
    return {};
}

GraphImage DepthPyramid::import(RenderGraph& graph) {
    return graph.import_image("Depth pyramid", kept_.image, state_);
}

void DepthPyramid::add_to(RenderGraph& graph, GraphImage depth, GraphImage pyramid) {
    filled_ = true;
    graph.add_pass("Depth pyramid")
        .uses(depth, Use::ComputeSampled)
        .uses(pyramid, Use::ComputeImage, Before::Discard)
        .record([this, depth](const PassContext& pass) {
            const rhi::ComputePipeline& pipeline = reduce_.pipeline();
            const auto set = pass.sets->allocate(pipeline.set_layouts()[0], "Depth");
            if (!set) {
                PLATO_LOG_ERROR("No depth pyramid: {}", set.error());
                filled_ = false;
                return;
            }
            rhi::write_image(*device_, *set, 0, pass.graph->view(depth), sampler_.handle(),
                             access_of(Use::ComputeSampled, VK_IMAGE_ASPECT_DEPTH_BIT).layout);
            pipeline.bind_set(pass.cmd, 0, *set);
            pipeline.bind_set(pass.cmd, 1, kept_.mips);
            VkExtent2D from = picture_;
            for (u32 mip = 0; mip < kept_.image.mips(); ++mip) {
                if (mip > 0) {
                    // Each is made from the one before. The graph sees the image as a whole.
                    compute_after_compute(pass.cmd);
                }
                const VkExtent2D to = mip_size(kept_.image.extent(), mip);
                const PyramidConstants constants{
                    .from = {from.width, from.height}, .to = {to.width, to.height}, .mip = mip};
                pipeline.dispatch(pass.cmd, &constants, sizeof(constants),
                                  (to.width + group_size - 1) / group_size,
                                  (to.height + group_size - 1) / group_size);
                from = to;
            }
        });
}

} // namespace plato::render
