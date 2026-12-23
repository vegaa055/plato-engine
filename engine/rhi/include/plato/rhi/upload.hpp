// StagingUploader: gets CPU data into device-local buffers and images.
//
// upload() copies the bytes into a fresh host-visible staging buffer at once, so the
// caller's memory can go away. record() then writes every pending copy into a command
// buffer, followed by one memory barrier that makes the data visible to vertex input,
// index fetch and shaders (images are left in SHADER_READ_ONLY_OPTIMAL). The renderer records them
// at the start of a frame, ahead of the draws that read them, so new meshes can be drawn the frame
// they are uploaded. Staging buffers are retired through the deletion queue once that frame
// completes.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/buffer.hpp>

#include <cstddef>
#include <span>
#include <vector>

namespace plato::rhi {

class DeletionQueue;

class StagingUploader {
public:
    explicit StagingUploader(const Device& device) noexcept
        : device_(&device) {}

    /// Copy `data` to `destination` at `offset`. `destination` must have
    /// TRANSFER_DST usage and outlive the next record().
    [[nodiscard]] Result<void> upload(const Buffer& destination, std::span<const std::byte> data,
                                      u64 offset = 0);

    /// Where a mip of an image is in the data for it.
    struct ImagePart {
        u32 mip = 0;
        VkExtent2D extent{};
        u64 offset = 0; ///< a multiple of the size of the format's blocks (of 16 always is)
    };
    /// Copy `data` to the mips of `destination` that `parts` names; what the others hold is
    /// lost. The same goes for it as for a buffer.
    [[nodiscard]] Result<void> upload(const Image& destination, std::span<const std::byte> data,
                                      std::span<const ImagePart> parts);

    /// Record the pending copies and the barrier into `cmd`; the staging buffers are
    /// freed once the GPU timeline reaches `safe_after` (the value that command
    /// buffer's submission signals).
    void record(VkCommandBuffer cmd, DeletionQueue& deletions, u64 safe_after);

    [[nodiscard]] bool empty() const noexcept { return pending_.empty() && images_.empty(); }
    [[nodiscard]] usize pending() const noexcept { return pending_.size() + images_.size(); }
    /// Bytes uploaded over the uploader's life.
    [[nodiscard]] u64 total_bytes() const noexcept { return total_bytes_; }

    /// Drop pending uploads without recording them (shutdown).
    void clear() noexcept {
        pending_.clear();
        images_.clear();
    }

private:
    struct Pending {
        Buffer staging;
        VkBuffer destination = VK_NULL_HANDLE;
        u64 offset = 0;
    };
    struct PendingImage {
        Buffer staging;
        VkImage destination = VK_NULL_HANDLE;
        u32 mips = 0;
        std::vector<VkBufferImageCopy> regions;
    };

    [[nodiscard]] Result<Buffer> stage(std::span<const std::byte> data);

    const Device* device_;
    std::vector<Pending> pending_;
    std::vector<PendingImage> images_;
    u64 total_bytes_ = 0;
};

} // namespace plato::rhi
