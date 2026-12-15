// Buffers, images and staging uploads on a real (headless) device. Skipped without Vulkan.

#include <plato/rhi/buffer.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/upload.hpp>

#include <doctest/doctest.h>

#include <cstring>
#include <numeric>
#include <vector>

using namespace plato;
using namespace plato::rhi;

namespace {

/// Record with `record_commands`, submit, and wait for the GPU to finish.
template <class Record>
bool run_commands(const Device& device, Record&& record_commands) {
    const VkDevice vk = device.device();
    VkCommandPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.queueFamilyIndex = device.graphics_queue().family;
    VkCommandPool pool = VK_NULL_HANDLE;
    if (vkCreateCommandPool(vk, &pool_info, nullptr, &pool) != VK_SUCCESS) {
        return false;
    }
    VkCommandBufferAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc.commandPool = pool;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    bool ok = vkAllocateCommandBuffers(vk, &alloc, &cmd) == VK_SUCCESS;

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    ok = ok && vkBeginCommandBuffer(cmd, &begin) == VK_SUCCESS;
    if (ok) {
        record_commands(cmd);
        ok = vkEndCommandBuffer(cmd) == VK_SUCCESS;
    }
    VkCommandBufferSubmitInfo command_info{};
    command_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    command_info.commandBuffer = cmd;
    VkSubmitInfo2 submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &command_info;
    ok = ok &&
         vkQueueSubmit2(device.graphics_queue().queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS;
    device.wait_idle();
    vkDestroyCommandPool(vk, pool, nullptr);
    return ok;
}

} // namespace

TEST_CASE("staging uploads reach GPU-only buffers") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }

    std::vector<u32> data(1000);
    std::iota(data.begin(), data.end(), 7U);
    const auto bytes = std::as_bytes(std::span(data));

    auto gpu = Buffer::create(
        *device, {.name = "GPU",
                  .size = bytes.size() + 64,
                  .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                  .memory = MemoryUsage::GpuOnly});
    auto readback = Buffer::create(*device, {.name = "Readback",
                                             .size = bytes.size(),
                                             .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                             .memory = MemoryUsage::Readback});
    REQUIRE(gpu.has_value());
    REQUIRE(readback.has_value());
    CHECK(gpu->mapped().empty()); // GPU-only memory is not mapped
    REQUIRE(readback->mapped().size() == bytes.size());

    StagingUploader uploader(*device);
    CHECK(uploader.empty());
    // Out of range: nothing queued.
    CHECK_FALSE(uploader.upload(*gpu, bytes, 128).has_value());
    REQUIRE(uploader.upload(*gpu, bytes, 64).has_value());
    CHECK(uploader.pending() == 1);
    CHECK(uploader.total_bytes() == bytes.size());

    DeletionQueue deletions;
    const bool ran = run_commands(*device, [&](VkCommandBuffer cmd) {
        uploader.record(cmd, deletions, 1);
        // The uploader's barrier orders its copies before later copies' reads.
        const VkBufferCopy region{.srcOffset = 64, .dstOffset = 0, .size = bytes.size()};
        vkCmdCopyBuffer(cmd, gpu->handle(), readback->handle(), 1, &region);
    });
    REQUIRE(ran);
    CHECK(uploader.empty());
    CHECK(deletions.size() == 1); // the staging buffer, retired with the submission
    CHECK(deletions.collect(1) == 1);

    CHECK(std::memcmp(readback->mapped().data(), bytes.data(), bytes.size()) == 0);
    CHECK(device->validation_counts().errors == 0);
}

TEST_CASE("depth images are created with a view") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    auto depth = Image::create(*device, {.name = "Depth",
                                         .extent = {.width = 640, .height = 360},
                                         .format = VK_FORMAT_D32_SFLOAT,
                                         .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                         .aspect = VK_IMAGE_ASPECT_DEPTH_BIT});
    REQUIRE(depth.has_value());
    CHECK(depth->handle() != VK_NULL_HANDLE);
    CHECK(depth->view() != VK_NULL_HANDLE);
    CHECK(depth->format() == VK_FORMAT_D32_SFLOAT);
    CHECK(depth->extent().width == 640);

    Image moved = std::move(*depth);
    CHECK(moved.handle() != VK_NULL_HANDLE);
    CHECK(depth->handle() == VK_NULL_HANDLE); // NOLINT(bugprone-use-after-move)

    // A zero-sized image is an argument error, not a Vulkan error.
    auto empty = Image::create(*device, {.name = "Empty",
                                         .extent = {.width = 0, .height = 0},
                                         .format = VK_FORMAT_D32_SFLOAT,
                                         .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                         .aspect = VK_IMAGE_ASPECT_DEPTH_BIT});
    CHECK_FALSE(empty.has_value());
    CHECK(device->validation_counts().errors == 0);
}
