// GPU timestamps, command labels and memory statistics on a real (headless) device.
// Skipped without Vulkan.
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/gpu_profiler.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <string_view>

using namespace plato;
using namespace plato::rhi;

namespace {

/// One primary command buffer from a pool that lives as long as this object.
struct Commands {
    const Device& device;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;

    explicit Commands(const Device& d)
        : device(d) {
        VkCommandPoolCreateInfo pool_info{};
        pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool_info.queueFamilyIndex = device.graphics_queue().family;
        REQUIRE(vkCreateCommandPool(device.device(), &pool_info, nullptr, &pool) == VK_SUCCESS);
        VkCommandBufferAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        alloc.commandPool = pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        REQUIRE(vkAllocateCommandBuffers(device.device(), &alloc, &cmd) == VK_SUCCESS);
    }
    ~Commands() {
        device.wait_idle();
        vkDestroyCommandPool(device.device(), pool, nullptr);
    }
    Commands(const Commands&) = delete;
    Commands& operator=(const Commands&) = delete;
    Commands(Commands&&) = delete;
    Commands& operator=(Commands&&) = delete;

    void begin() const {
        VkCommandBufferBeginInfo info{};
        info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        REQUIRE(vkBeginCommandBuffer(cmd, &info) == VK_SUCCESS);
    }
    void submit_and_wait() const {
        REQUIRE(vkEndCommandBuffer(cmd) == VK_SUCCESS);
        VkCommandBufferSubmitInfo command_info{};
        command_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        command_info.commandBuffer = cmd;
        VkSubmitInfo2 submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submit.commandBufferInfoCount = 1;
        submit.pCommandBufferInfos = &command_info;
        REQUIRE(vkQueueSubmit2(device.graphics_queue().queue, 1, &submit, VK_NULL_HANDLE) ==
                VK_SUCCESS);
        device.wait_idle();
    }
};

} // namespace

TEST_CASE("the GPU profiler times labelled zones per frame slot") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    CHECK_FALSE(GpuProfiler::create(*device, 0).has_value());
    auto created = GpuProfiler::create(*device, 2, 3);
    REQUIRE(created.has_value());
    GpuProfiler& profiler = *created;
    if (!profiler.enabled()) {
        MESSAGE("Skipped: this GPU cannot time its graphics queue");
        return;
    }
    CHECK_FALSE(profiler.collect(0)); // nothing recorded yet

    // Some real work to time: fill each half of a 64 MiB buffer (different halves, so
    // the two fills need no barrier between them).
    auto buffer = Buffer::create(*device, {.name = "Fill target",
                                           .size = u64{64} << 20,
                                           .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                           .memory = MemoryUsage::GpuOnly});
    REQUIRE(buffer.has_value());

    const VkDeviceSize half = VkDeviceSize{32} << 20;
    Commands commands(*device);
    commands.begin();
    profiler.begin_frame(commands.cmd, 1);
    {
        const GpuScope scope(*device, &profiler, commands.cmd, "First fill");
        vkCmdFillBuffer(commands.cmd, buffer->handle(), 0, half, 1);
    }
    {
        const GpuScope scope(*device, &profiler, commands.cmd, "Second fill");
        vkCmdFillBuffer(commands.cmd, buffer->handle(), half, half, 2);
    }
    { const GpuScope same_name(*device, &profiler, commands.cmd, "First fill"); }
    {
        // Past max_zones (3): labelled, not timed.
        const GpuScope scope(*device, &profiler, commands.cmd, "Untimed");
    }
    { const GpuScope label_only(*device, nullptr, commands.cmd, "Label only"); }
    profiler.end_frame(commands.cmd);
    commands.submit_and_wait();

    CHECK_FALSE(profiler.collect(0)); // a different slot
    REQUIRE(profiler.collect(1));
    REQUIRE(profiler.zones().size() == 2); // the two of one name are one
    CHECK(profiler.zones()[0].name == std::string_view("First fill"));
    CHECK(profiler.zones()[1].name == std::string_view("Second fill"));
    f64 zone_total = 0.0;
    for (const GpuTiming& zone : profiler.zones()) {
        CHECK(zone.milliseconds > 0.0); // filling 32 MiB takes measurable time
        CHECK(zone.milliseconds < 1000.0);
        zone_total += zone.milliseconds;
    }
    CHECK(profiler.frame_ms() >= zone_total * 0.99);
    CHECK_FALSE(profiler.collect(1)); // collected once

    CHECK(device->validation_counts().errors == 0);
}

TEST_CASE("memory heaps report this allocator's blocks") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    const auto before = device->memory_heaps();
    REQUIRE_FALSE(before.empty());
    const auto vram = std::ranges::find_if(before, &MemoryHeapStats::device_local);
    REQUIRE(vram != before.end());
    CHECK(vram->size > 0);
    CHECK(vram->budget > 0);
    CHECK(vram->budget <= vram->size);

    const u64 size = u64{48} << 20;
    auto buffer = Buffer::create(*device, {.name = "Big",
                                           .size = size,
                                           .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                           .memory = MemoryUsage::GpuOnly});
    REQUIRE(buffer.has_value());
    device->set_frame_index(1);
    const auto after = device->memory_heaps();
    u64 used_before = 0;
    u64 used_after = 0;
    u32 allocations_after = 0;
    for (usize i = 0; i < after.size(); ++i) {
        used_before += before[i].used_bytes;
        used_after += after[i].used_bytes;
        allocations_after += after[i].allocations;
    }
    CHECK(used_after >= used_before + size);
    CHECK(allocations_after >= 1);
}
