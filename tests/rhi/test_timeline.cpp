// Timeline semaphore on a real (headless) device. Skipped without Vulkan.

#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/timeline.hpp>

#include <doctest/doctest.h>

using namespace plato;
using namespace plato::rhi;

namespace {

/// An empty submission that only signals the timeline.
bool signal(const Device& device, const Timeline& timeline, u64 value) {
    const VkSemaphoreSubmitInfo signal_info =
        timeline.signal_info(value, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
    VkSubmitInfo2 submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submit.signalSemaphoreInfoCount = 1;
    submit.pSignalSemaphoreInfos = &signal_info;
    return vkQueueSubmit2(device.graphics_queue().queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS;
}

} // namespace

TEST_CASE("the timeline counts GPU progress and drives deletions") {
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    auto created = Timeline::create(*device, "Test timeline");
    REQUIRE(created.has_value());
    Timeline& timeline = *created;

    CHECK(timeline.last_submitted() == 0);
    CHECK(timeline.completed().value() == 0);
    CHECK(timeline.wait(0).has_value()); // nothing to wait for

    DeletionQueue deletions;
    int destroyed = 0;

    for (int frame = 0; frame < 3; ++frame) {
        const u64 value = timeline.next_value();
        REQUIRE(signal(*device, timeline, value));
        deletions.push(value, [&destroyed] { ++destroyed; });
    }
    CHECK(timeline.last_submitted() == 3);

    REQUIRE(timeline.wait(3).has_value());
    const u64 completed = timeline.completed().value();
    CHECK(completed >= 3);
    CHECK(deletions.collect(completed) == 3);
    CHECK(destroyed == 3);

    device->wait_idle();
    if (device->validation_enabled()) {
        CHECK(device->validation_counts().errors == 0);
    }
}
