// Buffers, images, samplers, descriptor sets and staging uploads on a real (headless)
// device. Skipped without Vulkan.

#include <plato/rhi/buffer.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/descriptors.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/texture_table.hpp>
#include <plato/rhi/upload.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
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

TEST_CASE("layered and cube images get a view per layer, and a whole view") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    auto cascades = Image::create(
        *device, {.name = "Cascades",
                  .extent = {.width = 256, .height = 256},
                  .format = VK_FORMAT_D32_SFLOAT,
                  .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                  .layers = 4});
    REQUIRE(cascades.has_value());
    CHECK(cascades->layers() == 4);
    CHECK(cascades->view() != VK_NULL_HANDLE);
    for (u32 layer = 0; layer < 4; ++layer) {
        CHECK(cascades->layer_view(layer) != VK_NULL_HANDLE);
        CHECK(cascades->layer_view(layer) != cascades->view());
    }
    Image moved = std::move(*cascades);
    CHECK(moved.layers() == 4);
    CHECK(moved.layer_view(3) != VK_NULL_HANDLE);

    const VkImageUsageFlags color_usage =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    auto cube = Image::create(*device, {.name = "Sky",
                                        .extent = {.width = 64, .height = 64},
                                        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                        .usage = color_usage,
                                        .layers = 6,
                                        .cube = true});
    REQUIRE(cube.has_value());
    CHECK(cube->layers() == 6);
    // A cube is six square layers; anything else is an argument error.
    CHECK_FALSE(Image::create(*device, {.name = "Bad cube",
                                        .extent = {.width = 64, .height = 32},
                                        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                        .usage = color_usage,
                                        .layers = 6,
                                        .cube = true})
                    .has_value());
    CHECK_FALSE(Image::create(*device, {.name = "Bad cube",
                                        .extent = {.width = 64, .height = 64},
                                        .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                        .usage = color_usage,
                                        .layers = 4,
                                        .cube = true})
                    .has_value());
    CHECK(device->validation_counts().errors == 0);
}

TEST_CASE("images with mips get a view for each mip of each layer") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    ImageDesc desc{.name = "Light",
                   .extent = {.width = 64, .height = 64},
                   .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                   .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                   .layers = 6,
                   .cube = true,
                   .mips = 7};
    const auto cube = Image::create(*device, desc);
    REQUIRE(cube.has_value());
    CHECK(cube->mips() == 7);
    std::vector<VkImageView> views{cube->view()};
    for (u32 mip = 0; mip < 7; ++mip) {
        for (u32 layer = 0; layer < 6; ++layer) {
            const VkImageView view = cube->layer_view(layer, mip);
            CHECK(view != VK_NULL_HANDLE);
            CHECK_FALSE(std::ranges::contains(views, view));
            views.push_back(view);
        }
    }
    // One layer with mips: view() is all of them, layer_view(0) the first alone.
    desc.layers = 1;
    desc.cube = false;
    const auto flat = Image::create(*device, desc);
    REQUIRE(flat.has_value());
    CHECK(flat->layer_view(0) != flat->view());
    // 64 halves six times; there is no eighth mip, and no image without one.
    desc.mips = 8;
    CHECK_FALSE(Image::create(*device, desc).has_value());
    desc.mips = 0;
    CHECK_FALSE(Image::create(*device, desc).has_value());
    auto sampler = Sampler::create(*device, {.name = "Mips", .mips = true});
    CHECK(sampler.has_value());
    CHECK(device->validation_counts().errors == 0);
}

TEST_CASE("a texture goes up with its mips, and gets a number in the table") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    {
        auto table = TextureTable::create(*device);
        REQUIRE(table.has_value());
        CHECK(table->set() != VK_NULL_HANDLE);
        const auto image = Image::create(
            *device, {.name = "Texture",
                      .extent = {.width = 4, .height = 4},
                      .format = VK_FORMAT_R8G8B8A8_SRGB,
                      .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      .mips = 3});
        REQUIRE(image.has_value());
        const auto one = table->add(image->view());
        const auto two = table->add(image->view());
        REQUIRE(one.has_value());
        REQUIRE(two.has_value());
        CHECK(*one != *two);
        CHECK(table->size() == 2);
        table->free(*one);
        CHECK(table->size() == 1);
        CHECK(table->add(image->view()).value() == *one); // numbers are used again
        for (u32 i = table->size(); i < TextureTable::capacity; ++i) {
            REQUIRE(table->add(image->view()).has_value());
        }
        CHECK_FALSE(table->add(image->view()).has_value()); // full

        // Each mip from its own place, and none from outside what there is.
        StagingUploader uploader(*device);
        const std::vector<std::byte> pixels(4 * (16 + 4 + 1) + 12);
        const std::array<StagingUploader::ImagePart, 3> parts{
            {{.mip = 0, .extent = {.width = 4, .height = 4}, .offset = 0},
             {.mip = 1, .extent = {.width = 2, .height = 2}, .offset = 64},
             {.mip = 2, .extent = {.width = 1, .height = 1}, .offset = 80}}};
        CHECK(uploader.upload(*image, pixels, parts).has_value());
        CHECK_FALSE(uploader.empty());
        DeletionQueue deletions;
        CHECK(run_commands(*device,
                           [&](VkCommandBuffer cmd) { uploader.record(cmd, deletions, 1); }));
        deletions.flush();
        CHECK(uploader.empty());
    }
    CHECK(device->validation_counts().errors == 0);
}

TEST_CASE("a volume is a 3D image of one layer and one mip") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    ImageDesc desc{.name = "Volume",
                   .extent = {.width = 32, .height = 16},
                   .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                   .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                   .depth = 8};
    const auto volume = Image::create(*device, desc);
    REQUIRE(volume.has_value());
    CHECK(volume->view() != VK_NULL_HANDLE);
    desc.layers = 2;
    CHECK_FALSE(Image::create(*device, desc).has_value());
    desc.layers = 1;
    desc.mips = 2;
    CHECK_FALSE(Image::create(*device, desc).has_value());
    desc.mips = 1;
    desc.depth = 0;
    CHECK_FALSE(Image::create(*device, desc).has_value());
    CHECK(device->validation_counts().errors == 0);
}

TEST_CASE("descriptor sets point shaders at images through samplers") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    auto image = Image::create(
        *device, {.name = "Shadow map",
                  .extent = {.width = 64, .height = 64},
                  .format = VK_FORMAT_D32_SFLOAT,
                  .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                  .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                  .layers = 2});
    auto shadow = Sampler::create(*device, {.name = "Shadow",
                                            .address = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
                                            .compare = true,
                                            .border = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK});
    auto linear = Sampler::create(*device, {.name = "Linear"});
    REQUIRE(image.has_value());
    REQUIRE(shadow.has_value());
    REQUIRE(linear.has_value());
    CHECK(static_cast<bool>(*shadow));
    Sampler moved = std::move(*linear);
    CHECK(static_cast<bool>(moved));
    CHECK_FALSE(static_cast<bool>(*linear)); // NOLINT(bugprone-use-after-move)

    const VkDescriptorSetLayoutBinding binding{.binding = 0,
                                               .descriptorType =
                                                   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               .descriptorCount = 1,
                                               .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                               .pImmutableSamplers = nullptr};
    auto layout = DescriptorSetLayout::create(*device, "Shadow set", {&binding, 1});
    REQUIRE(layout.has_value());
    const VkDescriptorPoolSize size{.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                    .descriptorCount = 2};
    auto pool = DescriptorPool::create(*device, "Shadow sets", 2, {&size, 1});
    REQUIRE(pool.has_value());
    auto first = pool->allocate(*layout, "First");
    auto second = pool->allocate(*layout, "Second");
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    CHECK(*first != *second);
    CHECK_FALSE(pool->allocate(*layout, "Third").has_value()); // two sets, no more
    pool->reset();                                             // takes both back
    first = pool->allocate(*layout, "First again");
    second = pool->allocate(layout->handle(), "Second again");
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());

    write_image(*device, *first, 0, image->view(), shadow->handle(),
                VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
    write_image(*device, *second, 0, image->view(), moved.handle(),
                VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
    CHECK(device->validation_counts().errors == 0);
}
