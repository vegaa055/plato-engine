#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/upload.hpp>

#include <cstring>
#include <utility>

namespace plato::rhi {

namespace {

/// All of an image's mips from one layout to another.
VkImageMemoryBarrier2 image_barrier(VkImage image, u32 mips, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                .baseMipLevel = 0,
                                .levelCount = mips,
                                .baseArrayLayer = 0,
                                .layerCount = 1};
    return barrier;
}

} // namespace

Result<Buffer> StagingUploader::stage(std::span<const std::byte> data) {
    auto staging = Buffer::create(*device_, {.name = "Staging",
                                             .size = data.size(),
                                             .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                             .memory = MemoryUsage::Upload});
    if (staging) {
        std::memcpy(staging->mapped().data(), data.data(), data.size());
        total_bytes_ += data.size();
    }
    return staging;
}

Result<void> StagingUploader::upload(const Image& destination, std::span<const std::byte> data,
                                     std::span<const ImagePart> parts) {
    if (data.empty() || parts.empty()) {
        return {};
    }
    PendingImage pending{.staging = {},
                         .destination = destination.handle(),
                         .mips = destination.mips(),
                         .regions = {}};
    for (const ImagePart& part : parts) {
        if (part.mip >= destination.mips() || part.offset >= data.size()) {
            return fail(ErrorCode::InvalidArgument,
                        "upload to mip {} from byte {}: the image has {} mips, the data {} bytes",
                        part.mip, part.offset, destination.mips(), data.size());
        }
        pending.regions.push_back({.bufferOffset = part.offset,
                                   .bufferRowLength = 0,
                                   .bufferImageHeight = 0,
                                   .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                                        .mipLevel = part.mip,
                                                        .baseArrayLayer = 0,
                                                        .layerCount = 1},
                                   .imageOffset = {},
                                   .imageExtent = {.width = part.extent.width,
                                                   .height = part.extent.height,
                                                   .depth = 1}});
    }
    auto staging = stage(data);
    if (!staging) {
        return std::unexpected(staging.error());
    }
    pending.staging = std::move(*staging);
    images_.push_back(std::move(pending));
    return {};
}

Result<void> StagingUploader::upload(const Buffer& destination, std::span<const std::byte> data,
                                     u64 offset) {
    if (data.empty()) {
        return {};
    }
    if (offset + data.size() > destination.size()) {
        return fail(ErrorCode::InvalidArgument,
                    "upload of {} bytes at {} overflows a {}-byte buffer", data.size(), offset,
                    destination.size());
    }
    auto staging = stage(data);
    if (!staging) {
        return std::unexpected(staging.error());
    }
    pending_.push_back(
        {.staging = std::move(*staging), .destination = destination.handle(), .offset = offset});
    return {};
}

void StagingUploader::record(VkCommandBuffer cmd, DeletionQueue& deletions, u64 safe_after) {
    if (empty()) {
        return;
    }
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    std::vector<VkImageMemoryBarrier2> to_write;
    std::vector<VkImageMemoryBarrier2> to_read;
    for (const PendingImage& upload : images_) {
        VkImageMemoryBarrier2 barrier =
            image_barrier(upload.destination, upload.mips, VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_NONE;
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        to_write.push_back(barrier);
        barrier =
            image_barrier(upload.destination, upload.mips, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask =
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        to_read.push_back(barrier);
    }
    if (!images_.empty()) {
        dependency.imageMemoryBarrierCount = static_cast<u32>(to_write.size());
        dependency.pImageMemoryBarriers = to_write.data();
        vkCmdPipelineBarrier2(cmd, &dependency);
    }
    for (const PendingImage& upload : images_) {
        vkCmdCopyBufferToImage(cmd, upload.staging.handle(), upload.destination,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                               static_cast<u32>(upload.regions.size()), upload.regions.data());
    }
    for (const Pending& upload : pending_) {
        const VkBufferCopy region{
            .srcOffset = 0, .dstOffset = upload.offset, .size = upload.staging.size()};
        vkCmdCopyBuffer(cmd, upload.staging.handle(), upload.destination, 1, &region);
    }

    // One barrier for all of them: copies done before anything reads the data.
    VkMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT |
                           VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                           VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                           VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT |
                            VK_ACCESS_2_UNIFORM_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                            VK_ACCESS_2_TRANSFER_READ_BIT;
    if (device_->ray_query()) { // which reads vertices and indices
        barrier.dstStageMask |= VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
        barrier.dstAccessMask |= VK_ACCESS_2_SHADER_READ_BIT;
    }
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    dependency.imageMemoryBarrierCount = static_cast<u32>(to_read.size());
    dependency.pImageMemoryBarriers = to_read.data();
    vkCmdPipelineBarrier2(cmd, &dependency);

    // The GPU reads the staging buffers until this submission completes.
    deletions.push(safe_after,
                   [retired = std::move(pending_), images = std::move(images_)]() mutable {
                       retired.clear();
                       images.clear();
                   });
    clear();
}

} // namespace plato::rhi
