// The one way to include Vulkan in Plato.
//
// volk provides the Vulkan declarations (built with VK_NO_PROTOTYPES) and loads every
// function at run time, so nothing links the Vulkan loader directly and a machine
// without Vulkan gets an error message instead of a missing-DLL crash.
#pragma once

#include <plato/core/assert.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <string>
#include <string_view>

#include <volk.h>

namespace plato::rhi {

/// The Vulkan version Plato requires: dynamic rendering and synchronization2 are core.
inline constexpr u32 required_api_version = VK_API_VERSION_1_3;

/// "VK_ERROR_DEVICE_LOST" and so on.
[[nodiscard]] std::string_view to_string(VkResult result) noexcept;

/// "1.3.280"
[[nodiscard]] std::string format_api_version(u32 version);

/// A format's name without the VK_FORMAT_ prefix ("R32G32B32_SFLOAT"), or "other".
[[nodiscard]] std::string_view to_string(VkFormat format) noexcept;

/// Turn a failed VkResult into an Error naming the call.
[[nodiscard]] inline std::unexpected<Error> vk_fail(std::string_view what, VkResult result) {
    return fail(ErrorCode::GraphicsApi, "{} failed: {}", what, to_string(result));
}

/// Abort on a failed Vulkan call that has no sensible recovery (command recording and
/// the like). Calls that can fail for real reasons (out of memory, device lost,
/// out-of-date swapchain) are checked and handled explicitly instead.
#define PLATO_VK_VERIFY(call)                                                                      \
    do {                                                                                           \
        const VkResult plato_vk_result_ = (call);                                                  \
        PLATO_VERIFY(plato_vk_result_ == VK_SUCCESS, "{} failed: {}", #call,                       \
                     ::plato::rhi::to_string(plato_vk_result_));                                   \
    } while (false)

// --- Handle type -> VkObjectType, for debug names -----------------------------------

template <class Handle>
struct ObjectType; // only the specializations below exist

#define PLATO_VK_OBJECT_TYPES(X)                                                                   \
    X(VkInstance, VK_OBJECT_TYPE_INSTANCE)                                                         \
    X(VkPhysicalDevice, VK_OBJECT_TYPE_PHYSICAL_DEVICE)                                            \
    X(VkDevice, VK_OBJECT_TYPE_DEVICE)                                                             \
    X(VkQueue, VK_OBJECT_TYPE_QUEUE)                                                               \
    X(VkSemaphore, VK_OBJECT_TYPE_SEMAPHORE)                                                       \
    X(VkCommandBuffer, VK_OBJECT_TYPE_COMMAND_BUFFER)                                              \
    X(VkFence, VK_OBJECT_TYPE_FENCE)                                                               \
    X(VkDeviceMemory, VK_OBJECT_TYPE_DEVICE_MEMORY)                                                \
    X(VkBuffer, VK_OBJECT_TYPE_BUFFER)                                                             \
    X(VkImage, VK_OBJECT_TYPE_IMAGE)                                                               \
    X(VkEvent, VK_OBJECT_TYPE_EVENT)                                                               \
    X(VkQueryPool, VK_OBJECT_TYPE_QUERY_POOL)                                                      \
    X(VkBufferView, VK_OBJECT_TYPE_BUFFER_VIEW)                                                    \
    X(VkImageView, VK_OBJECT_TYPE_IMAGE_VIEW)                                                      \
    X(VkAccelerationStructureKHR, VK_OBJECT_TYPE_ACCELERATION_STRUCTURE_KHR)                       \
    X(VkShaderModule, VK_OBJECT_TYPE_SHADER_MODULE)                                                \
    X(VkPipelineCache, VK_OBJECT_TYPE_PIPELINE_CACHE)                                              \
    X(VkPipelineLayout, VK_OBJECT_TYPE_PIPELINE_LAYOUT)                                            \
    X(VkPipeline, VK_OBJECT_TYPE_PIPELINE)                                                         \
    X(VkDescriptorSetLayout, VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT)                                 \
    X(VkSampler, VK_OBJECT_TYPE_SAMPLER)                                                           \
    X(VkDescriptorPool, VK_OBJECT_TYPE_DESCRIPTOR_POOL)                                            \
    X(VkDescriptorSet, VK_OBJECT_TYPE_DESCRIPTOR_SET)                                              \
    X(VkCommandPool, VK_OBJECT_TYPE_COMMAND_POOL)                                                  \
    X(VkSurfaceKHR, VK_OBJECT_TYPE_SURFACE_KHR)                                                    \
    X(VkSwapchainKHR, VK_OBJECT_TYPE_SWAPCHAIN_KHR)

#define PLATO_VK_DEFINE_OBJECT_TYPE(Handle, Value)                                                 \
    template <>                                                                                    \
    struct ObjectType<Handle> {                                                                    \
        static constexpr VkObjectType value = Value;                                               \
    };
PLATO_VK_OBJECT_TYPES(PLATO_VK_DEFINE_OBJECT_TYPE)
#undef PLATO_VK_DEFINE_OBJECT_TYPE

/// Every Vulkan handle is a distinct pointer type on 64-bit targets, so a handle's
/// type alone tells us its VkObjectType.
template <class Handle>
concept VulkanHandle = requires { ObjectType<Handle>::value; };

} // namespace plato::rhi
