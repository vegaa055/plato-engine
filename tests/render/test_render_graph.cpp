// The render graph on a real (headless) device, under the validation layers. Skipped without
// Vulkan.
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/device.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <vector>

#include "render_graph.hpp"

using namespace plato;
using namespace plato::render;

namespace {

constexpr VkFormat rgba = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkExtent2D small{.width = 64, .height = 64};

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

void copy_out(const PassContext& pass, GraphImage image, const rhi::Buffer& to, u64 offset,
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

} // namespace

TEST_CASE("a graph on the GPU: images that share memory each keep their picture") {
    auto device =
        rhi::Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    constexpr usize images = 4;
    constexpr u64 picture = u64{small.width} * small.height * 4;
    auto pixels = rhi::Buffer::create(*device, {.name = "Pixels",
                                                .size = images * picture,
                                                .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                .memory = rhi::MemoryUsage::Readback});
    REQUIRE(pixels);
    rhi::DeletionQueue deletions;
    {
        const Commands commands(*device);
        RenderGraph graph(*device);
        AccessState pixels_state;
        u32 wasted = 0;
        // Each image is filled with its own colour and copied out, one after another.
        const auto frame = [&](VkExtent2D extent, bool uploads, f32 blue) {
            graph.begin();
            const GraphBuffer out = graph.import_buffer("Pixels", pixels_state);
            if (uploads) { // moves every later pass along by one
                graph.add_pass("Uploads").keep();
            }
            static constexpr std::array<std::string_view, images> names{"A", "B", "C", "D"};
            for (usize i = 0; i < images; ++i) {
                const GraphImage image =
                    graph.create_image({.name = names[i], .extent = extent, .format = rgba});
                graph.add_pass("Fill").color(image, vec4(f32(i) / 3.0F, 1.0F, blue, 1.0F));
                graph.add_pass("Over").color(image); // loads it: nothing may be lost
                graph.add_pass("Copy")
                    .uses(image, Use::CopySource)
                    .uses(out, Use::CopyTarget)
                    .record([&pixels, image, i, extent](const PassContext& pass) {
                        copy_out(pass, image, *pixels, i * picture, extent);
                    });
            }
            const GraphImage unused =
                graph.create_image({.name = "Unused", .extent = extent, .format = rgba});
            graph.add_pass("Wasted")
                .color(unused, vec4(0.0F))
                .record([&](const PassContext& /*pass*/) { ++wasted; });
            graph.finish(out, Use::CopyTarget);
            const VkCommandBuffer cmd = commands.begin();
            const auto done = graph.execute(cmd, nullptr, deletions, 0);
            REQUIRE_MESSAGE(done, (done ? "" : done.error().message));
            commands.submit(cmd);
        };
        frame(small, false, 0.0F);
        CHECK(graph.stats().passes == 3 * images);
        CHECK(graph.stats().dropped == 1);
        CHECK(graph.stats().transient_images == images); // the unused one is never made
        CHECK(graph.stats().transient_bytes * images == graph.stats().unshared_bytes);
        frame(small, true, 0.0F); // passes come and go: the same images
        frame(small, false, 1.0F);
        CHECK(graph.stats().rebuilds == 1);
        device->wait_idle();
        CHECK(wasted == 0);

        std::vector<u8> bytes(images * picture);
        std::memcpy(bytes.data(), pixels->mapped().data(), bytes.size());
        bool right = true;
        for (usize i = 0; i < images; ++i) {
            for (u64 at = i * picture; at < (i + 1) * picture; at += 4) {
                right = right && bytes[at] == i * 85 && bytes[at + 1] == 255 &&
                        bytes[at + 2] == 255 && bytes[at + 3] == 255;
            }
        }
        CHECK(right);

        frame({.width = 32, .height = 32}, false, 0.0F); // another size: other images
        CHECK(graph.stats().rebuilds == 2);
        CHECK(deletions.size() == 1);
        device->wait_idle();
        deletions.flush();

        // A pass that makes no sense: an error, and nothing recorded.
        graph.begin();
        const GraphImage empty =
            graph.create_image({.name = "Empty", .extent = small, .format = rgba});
        graph.add_pass("Reader").keep().uses(empty, Use::FragmentSampled);
        const VkCommandBuffer cmd = commands.begin();
        const auto refused = graph.execute(cmd, nullptr, deletions, 0);
        REQUIRE_FALSE(refused);
        CHECK(refused.error().message.find("'Reader'") != std::string::npos);
        graph.begin();
        const GraphImage one = graph.create_image({.name = "1", .extent = small, .format = rgba});
        const GraphImage two =
            graph.create_image({.name = "2", .extent = {.width = 8, .height = 8}, .format = rgba});
        graph.add_pass("Both").keep().color(one, vec4(0.0F)).color(two, vec4(0.0F));
        CHECK_FALSE(graph.execute(cmd, nullptr, deletions, 0));
        REQUIRE(vkEndCommandBuffer(cmd) == VK_SUCCESS);
    }
    CHECK(device->validation_counts().errors == 0);
    CHECK(device->validation_counts().warnings == 0);
}
