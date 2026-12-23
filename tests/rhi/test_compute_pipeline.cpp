// Compute pipelines on a real (headless) device. Skipped without Vulkan or compiled
// shaders.
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/pipeline.hpp>
#include <plato/rhi/shader.hpp>

#include <doctest/doctest.h>

#include <cstring>
#include <filesystem>
#include <vector>

using namespace plato;
using namespace plato::rhi;

namespace {

/// Mirrors FillConstants in shaders/compute_test.slang.
struct FillConstants {
    VkDeviceAddress values = 0;
    u32 count = 0;
    u32 first = 0;
};

} // namespace

TEST_CASE("a compute pipeline runs its shader on a buffer, reached by its address") {
    const std::filesystem::path directory(PLATO_TEST_SHADER_DIR);
    if (!std::filesystem::exists(directory / "compute_test.spv")) {
        MESSAGE("Skipped: the test shaders were not built (no slangc)");
        return;
    }
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    const auto code = load_spirv(directory / "compute_test.spv");
    REQUIRE(code);
    const auto shader = ShaderModule::create(*device, *code, "compute_test");
    REQUIRE(shader);
    auto created = ComputePipeline::create(
        *device, {.name = "Fill", .stage = {.module = &*shader, .entry_point = "fill_main"}});
    REQUIRE_MESSAGE(created.has_value(), (created ? "" : created.error().message));
    const ComputePipeline pipeline = std::move(*created);
    CHECK_FALSE(static_cast<bool>(*created)); // NOLINT(bugprone-use-after-move): moved from
    CHECK(pipeline.push_constants().size == sizeof(FillConstants));

    CHECK(pipeline.set_layouts().empty());

    // Descriptors are the shader's business: the layouts of their sets come with it.
    const auto bound_code = load_spirv(directory / "compute_bound_test.spv");
    REQUIRE(bound_code);
    const auto bound = ShaderModule::create(*device, *bound_code, "compute_bound_test");
    REQUIRE(bound);
    const auto with_set = ComputePipeline::create(
        *device, {.name = "Bound", .stage = {.module = &*bound, .entry_point = "bound_main"}});
    REQUIRE(with_set);
    CHECK(with_set->set_layouts().size() == 1);
    CHECK(with_set->push_constants().size == 0);

    // Refused: an entry point that is not there, another kind of shader.
    CHECK_FALSE(ComputePipeline::create(
        *device, {.name = "None", .stage = {.module = &*shader, .entry_point = "no_main"}}));
    const auto other_code = load_spirv(directory / "reflect_test.spv");
    REQUIRE(other_code);
    const auto other = ShaderModule::create(*device, *other_code, "reflect_test");
    REQUIRE(other);
    CHECK_FALSE(ComputePipeline::create(
        *device, {.name = "Vertex", .stage = {.module = &*other, .entry_point = "vs_main"}}));

    constexpr u32 count = 1000; // not a whole number of groups
    auto buffer = Buffer::create(*device, {.name = "Values",
                                           .size = (count + 1) * sizeof(u32),
                                           .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = MemoryUsage::Readback});
    REQUIRE(buffer);
    std::memset(buffer->mapped().data(), 0xff, buffer->size());

    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.queueFamilyIndex = device->graphics_queue().family;
    REQUIRE(vkCreateCommandPool(device->device(), &pool_info, nullptr, &pool) == VK_SUCCESS);
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    REQUIRE(vkAllocateCommandBuffers(device->device(), &allocate, &cmd) == VK_SUCCESS);
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    REQUIRE(vkBeginCommandBuffer(cmd, &begin) == VK_SUCCESS);
    const FillConstants constants{.values = buffer->device_address(), .count = count, .first = 7};
    pipeline.dispatch(cmd, &constants, sizeof(constants), (count + 63) / 64);
    VkMemoryBarrier2 memory{};
    memory.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    memory.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    memory.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    memory.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    memory.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &memory;
    vkCmdPipelineBarrier2(cmd, &dependency);
    REQUIRE(vkEndCommandBuffer(cmd) == VK_SUCCESS);
    VkCommandBufferSubmitInfo commands{};
    commands.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    commands.commandBuffer = cmd;
    VkSubmitInfo2 submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &commands;
    REQUIRE(vkQueueSubmit2(device->graphics_queue().queue, 1, &submit, VK_NULL_HANDLE) ==
            VK_SUCCESS);
    device->wait_idle();
    vkDestroyCommandPool(device->device(), pool, nullptr);

    std::vector<u32> values(count + 1);
    std::memcpy(values.data(), buffer->mapped().data(), buffer->size());
    bool right = true;
    for (u32 i = 0; i < count; ++i) {
        right = right && values[i] == 7 + 3 * i;
    }
    CHECK(right);
    CHECK(values[count] == 0xffffffffU); // nothing past the end
    CHECK(device->validation_counts().errors == 0);
}
