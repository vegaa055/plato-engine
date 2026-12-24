// Acceleration structures on a real (headless) device. Skipped where there are no ray queries.
#include <plato/core/math.hpp>
#include <plato/rhi/acceleration_structure.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/device.hpp>

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstring>
#include <span>
#include <utility>

using namespace plato;
using namespace plato::rhi;

TEST_CASE("a device can be asked not to trace rays") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .ray_query = false});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    CHECK_FALSE(device->ray_query());
    CHECK(device->build_input_usage() == 0);
    CHECK(device->scratch_alignment() == 1);
}

TEST_CASE("acceleration structures are built on the GPU: triangles, boxes, instances") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    if (!device->ray_query()) {
        MESSAGE("Skipped: no ray queries");
        return;
    }
    CHECK(device->build_input_usage() != 0);
    struct Data {
        std::array<vec3, 3> vertices{vec3(0.0F), vec3(1.0F, 0.0F, 0.0F), vec3(0.0F, 1.0F, 0.0F)};
        std::array<u32, 3> indices{0, 1, 2};
        VkAabbPositionsKHR box{0.0F, 0.0F, 0.0F, 1.0F, 1.0F, 1.0F};
        alignas(16) std::array<VkAccelerationStructureInstanceKHR, 2> instances{};
    };
    auto input = Buffer::create(
        *device, {.name = "Input",
                  .size = sizeof(Data),
                  .usage = device->build_input_usage() | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                  .memory = MemoryUsage::Upload});
    REQUIRE(input);
    const VkDeviceAddress at = input->device_address();
    const auto triangles = AccelerationInput::triangles({.vertices = at + offsetof(Data, vertices),
                                                         .vertex_count = 3,
                                                         .vertex_stride = sizeof(vec3),
                                                         .indices = at + offsetof(Data, indices),
                                                         .triangle_count = 1});
    const auto boxes = AccelerationInput::boxes(at + offsetof(Data, box), 1);
    const auto instances = AccelerationInput::instances(at + offsetof(Data, instances), 2);
    CHECK(triangles.type() == VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR);
    CHECK(instances.type() == VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR);
    CHECK(instances.count() == 2);

    const u64 step = 65536;
    auto memory =
        Buffer::create(*device, {.name = "Structures",
                                 .size = 3 * step,
                                 .usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                                          VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                 .memory = MemoryUsage::GpuOnly});
    auto scratch = Buffer::create(*device, {.name = "Scratch",
                                            .size = 4 * step,
                                            .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                            .memory = MemoryUsage::GpuOnly});
    REQUIRE(memory);
    REQUIRE(scratch);
    const u64 alignment = device->scratch_alignment();
    const u64 first = (scratch->device_address() + alignment - 1) / alignment * alignment;
    std::array<AccelerationStructure, 3> made;
    std::array<AccelerationBuild, 3> builds;
    const std::array inputs{triangles, boxes, instances};
    for (usize i = 0; i < inputs.size(); ++i) {
        const AccelerationSizes sizes = inputs[i].sizes(*device);
        CHECK(sizes.structure > 0);
        REQUIRE(sizes.structure <= step);
        REQUIRE(sizes.scratch <= step);
        auto structure = AccelerationStructure::create(*device, {.name = "Structure",
                                                                 .type = inputs[i].type(),
                                                                 .buffer = memory->handle(),
                                                                 .offset = i * step,
                                                                 .size = sizes.structure});
        REQUIRE(structure);
        CHECK(structure->address() != 0);
        CHECK(structure->size() == sizes.structure);
        made[i] = std::move(*structure);
        CHECK(structure->handle() == VK_NULL_HANDLE); // NOLINT(bugprone-use-after-move)
        builds[i] = {.input = inputs[i], .target = made[i].handle(), .scratch = first + i * step};
    }
    Data data;
    for (usize i = 0; i < data.instances.size(); ++i) {
        VkAccelerationStructureInstanceKHR& instance = data.instances[i];
        instance.transform.matrix[0][0] = 1.0F;
        instance.transform.matrix[1][1] = 1.0F;
        instance.transform.matrix[2][2] = 1.0F;
        instance.mask = 0xFF;
        instance.accelerationStructureReference = made[i].address();
    }
    std::memcpy(input->mapped().data(), &data, sizeof(data));

    VkCommandPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.queueFamilyIndex = device->graphics_queue().family;
    VkCommandPool pool = VK_NULL_HANDLE;
    REQUIRE(vkCreateCommandPool(device->device(), &pool_info, nullptr, &pool) == VK_SUCCESS);
    VkCommandBufferAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = pool;
    allocate.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    REQUIRE(vkAllocateCommandBuffers(device->device(), &allocate, &cmd) == VK_SUCCESS);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    REQUIRE(vkBeginCommandBuffer(cmd, &begin) == VK_SUCCESS);
    build_acceleration(cmd, std::span(builds).first(2));
    after_acceleration_build(cmd);
    build_acceleration(cmd, std::span(builds).last(1));
    build_acceleration(cmd, {}); // nothing to do
    REQUIRE(vkEndCommandBuffer(cmd) == VK_SUCCESS);
    VkCommandBufferSubmitInfo commands{};
    commands.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    commands.commandBuffer = cmd;
    VkSubmitInfo2 submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &commands;
    CHECK(vkQueueSubmit2(device->graphics_queue().queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS);
    device->wait_idle();
    vkDestroyCommandPool(device->device(), pool, nullptr);
    CHECK(device->validation_counts().errors == 0);
}
