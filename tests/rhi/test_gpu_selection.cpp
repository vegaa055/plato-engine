#include <plato/rhi/gpu_selection.hpp>
#include <plato/rhi/vulkan.hpp>

#include <doctest/doctest.h>

#include <vector>

using namespace plato;
using namespace plato::rhi;

namespace {

constexpr u64 gib = 1024ULL * 1024ULL * 1024ULL;

GpuInfo gpu(std::string name, GpuType type, u64 memory, bool suitable = true) {
    return {.name = std::move(name),
            .type = type,
            .api_version = VK_API_VERSION_1_3,
            .device_local_bytes = memory,
            .suitable = suitable,
            .unsuitable_reason = suitable ? "" : "too old"};
}

} // namespace

TEST_CASE("discrete beats integrated, whatever the driver's order") {
    // This machine's layout, but with the integrated GPU made suitable.
    const std::vector gpus{gpu("Intel(R) UHD Graphics 630", GpuType::Integrated, 16 * gib),
                           gpu("NVIDIA GeForce RTX 2080 Ti", GpuType::Discrete, 11 * gib)};
    const auto choice = choose_gpu(gpus);
    REQUIRE(choice.has_value());
    CHECK(choice->index == 1);
    CHECK(choice->preference_honoured);
}

TEST_CASE("unsuitable GPUs are never chosen") {
    const std::vector gpus{gpu("Fast but too old", GpuType::Discrete, 24 * gib, false),
                           gpu("Slow but able", GpuType::Integrated, 2 * gib)};
    const auto choice = choose_gpu(gpus);
    REQUIRE(choice.has_value());
    CHECK(choice->index == 1);
}

TEST_CASE("no suitable GPU gives no choice") {
    const std::vector gpus{gpu("A", GpuType::Discrete, gib, false),
                           gpu("B", GpuType::Cpu, 0, false)};
    CHECK_FALSE(choose_gpu(gpus).has_value());
    CHECK_FALSE(choose_gpu({}).has_value());
}

TEST_CASE("among equal types, more device memory wins, then driver order") {
    const std::vector gpus{gpu("First", GpuType::Discrete, 8 * gib),
                           gpu("Bigger", GpuType::Discrete, 16 * gib),
                           gpu("Also big", GpuType::Discrete, 16 * gib)};
    CHECK(choose_gpu(gpus)->index == 1);
}

TEST_CASE("software rendering is the last resort") {
    const std::vector gpus{gpu("llvmpipe", GpuType::Cpu, 64 * gib),
                           gpu("Virtual", GpuType::Virtual, gib)};
    CHECK(choose_gpu(gpus)->index == 1);
    CHECK(choose_gpu(std::vector{gpus[0]})->index == 0);
}

TEST_CASE("preferences override the default rule") {
    const std::vector gpus{gpu("NVIDIA GeForce RTX 2080 Ti", GpuType::Discrete, 11 * gib),
                           gpu("Intel(R) UHD Graphics 630", GpuType::Integrated, 16 * gib),
                           gpu("Old GPU", GpuType::Discrete, 4 * gib, false)};

    SUBCASE("by index") {
        const auto choice = choose_gpu(gpus, {.index = 1});
        CHECK(choice->index == 1);
        CHECK(choice->preference_honoured);
    }
    SUBCASE("by name, ignoring case") {
        const auto choice = choose_gpu(gpus, {.name_contains = "uhd graphics"});
        CHECK(choice->index == 1);
        CHECK(choice->preference_honoured);
    }
    SUBCASE("integrated for power saving") {
        CHECK(choose_gpu(gpus, {.prefer_integrated = true})->index == 1);
    }
    SUBCASE("an unsuitable or missing match falls back and says so") {
        for (const GpuPreference& preference :
             {GpuPreference{.index = 2}, GpuPreference{.index = 9},
              GpuPreference{.name_contains = "Old GPU"},
              GpuPreference{.name_contains = "Radeon"}}) {
            const auto choice = choose_gpu(gpus, preference);
            REQUIRE(choice.has_value());
            CHECK(choice->index == 0);
            CHECK_FALSE(choice->preference_honoured);
        }
    }
}

TEST_CASE("parse_gpu_preference reads --gpu values") {
    CHECK(parse_gpu_preference("1").index == 1U);
    CHECK(parse_gpu_preference("integrated").prefer_integrated);
    const GpuPreference by_name = parse_gpu_preference("2080");
    CHECK(by_name.index == 2080U); // a number is always an index
    const GpuPreference named = parse_gpu_preference("RTX 2080");
    CHECK_FALSE(named.index.has_value());
    CHECK(named.name_contains == "RTX 2080");
    const GpuPreference empty = parse_gpu_preference("");
    CHECK_FALSE(empty.index.has_value());
    CHECK(empty.name_contains.empty());
}

TEST_CASE("Vulkan helpers") {
    CHECK(to_string(VK_ERROR_DEVICE_LOST) == "VK_ERROR_DEVICE_LOST");
    CHECK(to_string(VK_SUBOPTIMAL_KHR) == "VK_SUBOPTIMAL_KHR");
    CHECK(format_api_version(VK_MAKE_API_VERSION(0, 1, 3, 280)) == "1.3.280");
    static_assert(ObjectType<VkBuffer>::value == VK_OBJECT_TYPE_BUFFER);
    static_assert(ObjectType<VkSwapchainKHR>::value == VK_OBJECT_TYPE_SWAPCHAIN_KHR);
    static_assert(VulkanHandle<VkImage>);
    static_assert(!VulkanHandle<int*>);
}
