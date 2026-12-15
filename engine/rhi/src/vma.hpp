// Private: include VulkanMemoryAllocator configured for volk. volk.h must come first so
// VMA declares vmaImportVulkanFunctionsFromVolk(); VMA never links Vulkan functions
// itself, it is handed volk's.
#pragma once

#include <volk.h>

#define VMA_STATIC_VULKAN_FUNCTIONS 0
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#include <vk_mem_alloc.h>
