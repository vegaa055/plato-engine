// Commands for tests that draw on a real (headless) device.
#pragma once

#include <plato/rhi/buffer.hpp>
#include <plato/rhi/device.hpp>

#include <doctest/doctest.h>

#include "render_graph.hpp" // engine/render/src: internal to plato::render

namespace plato::test {

using render::GraphImage;
using render::PassContext;

struct Commands {
    const rhi::Device* device;
    VkCommandPool pool = VK_NULL_HANDLE;

    explicit Commands(const rhi::Device& on)
        : device(&on) {
        VkCommandPoolCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        info.queueFamilyIndex = on.graphics_queue().family;
        REQUIRE(vkCreateCommandPool(on.device(), &info, nullptr, &pool) == VK_SUCCESS);
    }
    Commands(const Commands&) = delete;
    Commands& operator=(const Commands&) = delete;
    Commands(Commands&&) = delete;
    Commands& operator=(Commands&&) = delete;
    ~Commands() {
        device->wait_idle();
        vkDestroyCommandPool(device->device(), pool, nullptr);
    }
    [[nodiscard]] VkCommandBuffer begin() const {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkCommandBufferAllocateInfo allocate{};
        allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocate.commandPool = pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        REQUIRE(vkAllocateCommandBuffers(device->device(), &allocate, &cmd) == VK_SUCCESS);
        VkCommandBufferBeginInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        REQUIRE(vkBeginCommandBuffer(cmd, &info) == VK_SUCCESS);
        return cmd;
    }
    /// Not waited for: the next frame's commands run while these may still.
    void submit(VkCommandBuffer cmd) const {
        REQUIRE(vkEndCommandBuffer(cmd) == VK_SUCCESS);
        VkCommandBufferSubmitInfo commands{};
        commands.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        commands.commandBuffer = cmd;
        VkSubmitInfo2 info{};
        info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        info.commandBufferInfoCount = 1;
        info.pCommandBufferInfos = &commands;
        REQUIRE(vkQueueSubmit2(device->graphics_queue().queue, 1, &info, VK_NULL_HANDLE) ==
                VK_SUCCESS);
    }
};

inline void copy_out(const PassContext& pass, GraphImage image, const rhi::Buffer& to, u64 offset,
                     VkExtent2D extent) {
    const VkBufferImageCopy region{.bufferOffset = offset,
                                   .bufferRowLength = 0,
                                   .bufferImageHeight = 0,
                                   .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                                        .mipLevel = 0,
                                                        .baseArrayLayer = 0,
                                                        .layerCount = 1},
                                   .imageOffset = {0, 0, 0},
                                   .imageExtent = {extent.width, extent.height, 1}};
    vkCmdCopyImageToBuffer(pass.cmd, pass.graph->image(image), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           to.handle(), 1, &region);
}

} // namespace plato::test
