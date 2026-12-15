#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/upload.hpp>

#include <cstring>
#include <utility>

namespace plato::rhi {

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
    auto staging = Buffer::create(*device_, {.name = "Staging",
                                             .size = data.size(),
                                             .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                             .memory = MemoryUsage::Upload});
    if (!staging) {
        return std::unexpected(staging.error());
    }
    std::memcpy(staging->mapped().data(), data.data(), data.size());
    pending_.push_back(
        {.staging = std::move(*staging), .destination = destination.handle(), .offset = offset});
    total_bytes_ += data.size();
    return {};
}

void StagingUploader::record(VkCommandBuffer cmd, DeletionQueue& deletions, u64 safe_after) {
    if (pending_.empty()) {
        return;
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
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dependency);

    // The GPU reads the staging buffers until this submission completes.
    deletions.push(safe_after, [retired = std::move(pending_)]() mutable { retired.clear(); });
    pending_.clear();
}

} // namespace plato::rhi
