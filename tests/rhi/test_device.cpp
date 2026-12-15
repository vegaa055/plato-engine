// Creates a real Vulkan device, headless (no window). Machines without Vulkan or
// without a Vulkan 1.3 GPU (most CI runners) skip these checks with a message.

#include <plato/rhi/device.hpp>

#include <doctest/doctest.h>

using namespace plato;
using namespace plato::rhi;

TEST_CASE("a headless device comes up validation-clean") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }

    CHECK(device->instance() != VK_NULL_HANDLE);
    CHECK(device->device() != VK_NULL_HANDLE);
    CHECK(device->surface() == VK_NULL_HANDLE);
    CHECK(device->allocator() != nullptr);
    CHECK(device->graphics_queue().queue != VK_NULL_HANDLE);
    CHECK(device->properties().apiVersion >= required_api_version);
    CHECK(device->gpu().suitable);
    CHECK_FALSE(device->gpus().empty());

    // Exercise a few calls with names attached, then check the layer had no complaints.
    VkFenceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VkFence fence = VK_NULL_HANDLE;
    REQUIRE(vkCreateFence(device->device(), &info, nullptr, &fence) == VK_SUCCESS);
    device->set_debug_name(fence, "Test fence");
    vkDestroyFence(device->device(), fence, nullptr);
    device->wait_idle();

    if (device->validation_enabled()) {
        CHECK(device->validation_counts().errors == 0);
    } else {
        MESSAGE("Validation layer not installed; error counting not exercised");
    }
}
