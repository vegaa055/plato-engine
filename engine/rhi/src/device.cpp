#include <plato/core/log.hpp>
#include <plato/platform/window.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <atomic>
#include <string>
#include <utility>
#include <vector>

#include "vma.hpp"
#include <VkBootstrap.h>

namespace plato::rhi {
namespace {

constexpr std::string_view validation_layer_name = "VK_LAYER_KHRONOS_validation";

bool instance_layer_available(std::string_view name) {
    u32 count = 0;
    if (vkEnumerateInstanceLayerProperties(&count, nullptr) != VK_SUCCESS) {
        return false;
    }
    std::vector<VkLayerProperties> layers(count);
    if (vkEnumerateInstanceLayerProperties(&count, layers.data()) != VK_SUCCESS) {
        return false;
    }
    return std::ranges::any_of(
        layers, [name](const VkLayerProperties& layer) { return layer.layerName == name; });
}

bool instance_extension_available(std::string_view name) {
    u32 count = 0;
    if (vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS) {
        return false;
    }
    std::vector<VkExtensionProperties> extensions(count);
    if (vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data()) != VK_SUCCESS) {
        return false;
    }
    return std::ranges::any_of(extensions, [name](const VkExtensionProperties& extension) {
        return extension.extensionName == name;
    });
}

GpuType to_gpu_type(VkPhysicalDeviceType type) noexcept {
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return GpuType::Integrated;
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return GpuType::Discrete;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return GpuType::Virtual;
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return GpuType::Cpu;
    default: return GpuType::Other;
    }
}

u64 device_local_bytes(const VkPhysicalDeviceMemoryProperties& memory) noexcept {
    u64 total = 0;
    for (u32 i = 0; i < memory.memoryHeapCount; ++i) {
        if ((memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0) {
            total += memory.memoryHeaps[i].size;
        }
    }
    return total;
}

/// Shared with the debug messenger callback, which may run on any thread.
struct MessageCounters {
    std::atomic<u64> errors{0};
    std::atomic<u64> warnings{0};
};

VKAPI_ATTR VkBool32 VKAPI_CALL debug_messenger_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT types,
    const VkDebugUtilsMessengerCallbackDataEXT* data, void* user_data) {
    auto* counters = static_cast<MessageCounters*>(user_data);
    const std::string_view message =
        (data != nullptr && data->pMessage != nullptr) ? data->pMessage : "(no message)";
    // The loader reports driver quirks as general warnings ("ICD ... does not export
    // ..."). Those are not problems with our usage, so they are only logged at debug.
    const bool about_our_usage = (types & (VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                           VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT)) != 0;

    if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0) {
        counters->errors.fetch_add(1, std::memory_order_relaxed);
        PLATO_LOG_ERROR("[vulkan] {}", message);
    } else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) != 0 &&
               about_our_usage) {
        counters->warnings.fetch_add(1, std::memory_order_relaxed);
        PLATO_LOG_WARN("[vulkan] {}", message);
    } else {
        PLATO_LOG_DEBUG("[vulkan] {}", message);
    }
    return VK_FALSE; // never abort the call
}

std::string vkb_error(std::error_code error, VkResult result) {
    if (result != VK_SUCCESS) {
        return std::format("{} ({})", error.message(), to_string(result));
    }
    return error.message();
}

} // namespace

struct Device::Impl {
    vkb::Instance instance;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    vkb::PhysicalDevice physical;
    vkb::Device device;
    VmaAllocator allocator = nullptr;
    QueueInfo graphics;
    QueueInfo present;
    std::vector<GpuInfo> gpus;
    usize gpu_index = 0;
    bool validation = false;
    bool debug_utils = false;
    bool block_compression = false;
    bool ray_query = false;
    u32 scratch_alignment = 1;
    MessageCounters messages;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    ~Impl() {
        // Reverse creation order. Any step may be missing if creation failed part-way.
        if (allocator != nullptr) {
            vmaDestroyAllocator(allocator);
        }
        if (device.device != VK_NULL_HANDLE) {
            vkb::destroy_device(device);
        }
        if (surface != VK_NULL_HANDLE) {
            vkb::destroy_surface(instance, surface);
        }
        if (instance.instance != VK_NULL_HANDLE) {
            vkb::destroy_instance(instance);
        }
    }

    Result<void> create_instance(const DeviceDesc& desc);
    Result<void> choose_physical_device(const DeviceDesc& desc);
    void choose_ray_query();
    Result<void> create_device();
    Result<void> create_allocator();
};

Result<void> Device::Impl::create_instance(const DeviceDesc& desc) {
    const bool layer_available = instance_layer_available(validation_layer_name);
    validation = desc.validation && layer_available;
    if (desc.validation && !layer_available) {
        PLATO_LOG_WARN("Vulkan validation requested but {} is not installed (it ships with the "
                       "Vulkan SDK); continuing without it",
                       validation_layer_name);
    }
    debug_utils = instance_extension_available(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

    vkb::InstanceBuilder builder(vkGetInstanceProcAddr);
    builder.set_app_name(desc.app_name)
        .set_engine_name("Plato Engine")
        .require_api_version(required_api_version)
        .set_headless(desc.window == nullptr)
        .request_validation_layers(validation);
    if (debug_utils) {
        // Also enables VK_EXT_debug_utils, which object names need even without validation.
        builder.set_debug_callback(debug_messenger_callback)
            .set_debug_callback_user_data_pointer(&messages)
            .set_debug_messenger_severity(VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                          VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
            .set_debug_messenger_type(VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                      VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                      VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT);
    }
    if (validation && desc.synchronization_validation) {
        builder.add_validation_feature_enable(
            VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT);
    }

    // vk-bootstrap enables the OS surface extensions itself; check that they cover
    // everything SDL needs for this window.
    if (desc.window != nullptr) {
        for (const char* extension : desc.window->vulkan_instance_extensions()) {
            if (!instance_extension_available(extension)) {
                return fail(ErrorCode::Unsupported,
                            "Vulkan instance extension {} (needed for the window) is missing",
                            extension);
            }
        }
    }

    auto built = builder.build();
    if (!built) {
        return fail(ErrorCode::GraphicsApi, "Could not create the Vulkan instance: {}",
                    vkb_error(built.error(), built.vk_result()));
    }
    instance = *built;
    volkLoadInstanceOnly(instance.instance);

    if (desc.window != nullptr) {
        auto created = desc.window->create_vulkan_surface(instance.instance);
        if (!created) {
            return std::unexpected(created.error());
        }
        surface = *created;
    }
    PLATO_LOG_INFO("Vulkan instance {} created (validation {}{})",
                   format_api_version(instance.api_version), validation ? "on" : "off",
                   validation && desc.synchronization_validation ? ", with synchronization" : "");
    return {};
}

Result<void> Device::Impl::choose_physical_device(const DeviceDesc& desc) {
    // Plato's baseline. Everything here is core in Vulkan 1.2/1.3 and supported by any
    // desktop GPU from the last several years.
    VkPhysicalDeviceVulkan13Features features13{};
    features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features13.dynamicRendering = VK_TRUE;               // render without VkRenderPass objects
    features13.synchronization2 = VK_TRUE;               // simpler, more precise barriers
    features13.shaderDemoteToHelperInvocation = VK_TRUE; // what Slang makes of discard

    VkPhysicalDeviceVulkan12Features features12{};
    features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    features12.bufferDeviceAddress = VK_TRUE; // GPU pointers into buffers
    features12.descriptorIndexing = VK_TRUE;  // arrays of images, by a number
    features12.runtimeDescriptorArray = VK_TRUE;
    features12.descriptorBindingPartiallyBound = VK_TRUE;
    // The texture table (texture_table.hpp): a number per pixel, and changed while in use.
    features12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
    features12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
    features12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
    features12.timelineSemaphore = VK_TRUE;
    features12.drawIndirectCount = VK_TRUE; // the GPU also says how many draws it wrote
    features12.scalarBlockLayout = VK_TRUE; // C++-like struct layout in shader buffers

    VkPhysicalDeviceVulkan11Features features11{};
    features11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    // SV_VertexID / SV_InstanceID: Slang emits them with BaseVertex/BaseInstance, which
    // need draw parameters.
    features11.shaderDrawParameters = VK_TRUE;

    VkPhysicalDeviceFeatures features10{};
    features10.samplerAnisotropy = VK_TRUE;
    features10.fillModeNonSolid = VK_TRUE; // wireframe debug views
    // Draws that the GPU writes for itself: many at once, each with its own instance.
    features10.multiDrawIndirect = VK_TRUE;
    features10.drawIndirectFirstInstance = VK_TRUE;
    // An image's mips as an array of images, by number (the depth pyramid).
    features10.shaderStorageImageArrayDynamicIndexing = VK_TRUE;
    features10.dualSrcBlend = VK_TRUE; // what is behind air, dimmed colour by colour

    vkb::PhysicalDeviceSelector selector = surface != VK_NULL_HANDLE
                                               ? vkb::PhysicalDeviceSelector(instance, surface)
                                               : vkb::PhysicalDeviceSelector(instance);
    selector.set_minimum_version(1, 3)
        .set_required_features(features10)
        .set_required_features_11(features11)
        .set_required_features_12(features12)
        .set_required_features_13(features13)
        .require_present(surface != VK_NULL_HANDLE)
        .allow_any_gpu_device_type(true); // we rank them ourselves (gpu_selection)

    auto selected = selector.select_devices();
    std::vector<vkb::PhysicalDevice> suitable;
    if (selected) {
        suitable = std::move(*selected);
    } else {
        for (const std::string& reason : selected.detailed_failure_reasons()) {
            PLATO_LOG_WARN("{}", reason);
        }
    }

    // Describe every GPU, suitable or not, so the log explains the choice.
    u32 count = 0;
    vkEnumeratePhysicalDevices(instance.instance, &count, nullptr);
    std::vector<VkPhysicalDevice> handles(count);
    vkEnumeratePhysicalDevices(instance.instance, &count, handles.data());

    std::vector<const vkb::PhysicalDevice*> by_index(handles.size(), nullptr);
    for (usize i = 0; i < handles.size(); ++i) {
        VkPhysicalDeviceProperties properties{};
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceProperties(handles[i], &properties);
        vkGetPhysicalDeviceMemoryProperties(handles[i], &memory);

        const auto match =
            std::ranges::find_if(suitable, [&](const vkb::PhysicalDevice& candidate) {
                return candidate.physical_device == handles[i];
            });
        GpuInfo info{.name = properties.deviceName,
                     .type = to_gpu_type(properties.deviceType),
                     .api_version = properties.apiVersion,
                     .device_local_bytes = device_local_bytes(memory),
                     .suitable = match != suitable.end(),
                     .unsuitable_reason = {}};
        if (match != suitable.end()) {
            by_index[i] = &*match;
        } else if (properties.apiVersion < required_api_version) {
            info.unsuitable_reason = std::format("supports Vulkan {} only, {} is required",
                                                 format_api_version(properties.apiVersion),
                                                 format_api_version(required_api_version));
        } else {
            info.unsuitable_reason = "missing a required feature or cannot present to the window";
        }
        gpus.push_back(std::move(info));
    }

    const auto choice = choose_gpu(gpus, desc.gpu);
    for (usize i = 0; i < gpus.size(); ++i) {
        const GpuInfo& gpu = gpus[i];
        const bool chosen = choice && choice->index == i;
        PLATO_LOG_INFO("GPU {}: {} ({}, Vulkan {}, {:.1f} GiB){}", i, gpu.name, to_string(gpu.type),
                       format_api_version(gpu.api_version),
                       static_cast<f64>(gpu.device_local_bytes) / (1024.0 * 1024.0 * 1024.0),
                       chosen         ? " <- selected"
                       : gpu.suitable ? ""
                                      : std::format(" - unsuitable: {}", gpu.unsuitable_reason));
    }
    if (!choice) {
        return fail(ErrorCode::Unsupported,
                    "No GPU supports Vulkan 1.3 with the features Plato needs ({} found)",
                    gpus.size());
    }
    if (!choice->preference_honoured) {
        PLATO_LOG_WARN("The requested GPU was not found or is unsuitable; using GPU {} instead",
                       choice->index);
    }

    gpu_index = choice->index;
    physical = *by_index[gpu_index];
    // Textures are unpacked where it is missing (some integrated GPUs, software ones).
    VkPhysicalDeviceFeatures compression{};
    compression.textureCompressionBC = VK_TRUE;
    block_compression = physical.enable_features_if_present(compression);
    if (desc.ray_query) {
        choose_ray_query();
    }
    // For the GPU-memory readout (Phase 1.5); harmless where unsupported.
    physical.enable_extension_if_present(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    return {};
}

void Device::Impl::choose_ray_query() {
    VkPhysicalDeviceAccelerationStructureFeaturesKHR structures{};
    structures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    structures.accelerationStructure = VK_TRUE;
    VkPhysicalDeviceRayQueryFeaturesKHR queries{};
    queries.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    queries.rayQuery = VK_TRUE;
    VkPhysicalDeviceFeatures integers{};
    integers.shaderInt64 = VK_TRUE; // shaders make a structure from its address, a 64-bit number
    // The extensions first: a feature of one that is not there must not be asked about. In that
    // case, none is enabled.
    const std::vector<const char*> extensions{VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
                                              VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                                              VK_KHR_RAY_QUERY_EXTENSION_NAME};
    ray_query = physical.enable_extensions_if_present(extensions) &&
                physical.enable_extension_features_if_present(structures) &&
                physical.enable_extension_features_if_present(queries) &&
                physical.enable_features_if_present(integers);
    if (!ray_query) {
        return;
    }
    VkPhysicalDeviceAccelerationStructurePropertiesKHR limits{};
    limits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
    VkPhysicalDeviceProperties2 properties{};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &limits;
    vkGetPhysicalDeviceProperties2(physical.physical_device, &properties);
    scratch_alignment = std::max(limits.minAccelerationStructureScratchOffsetAlignment, 1U);
}

Result<void> Device::Impl::create_device() {
    vkb::DeviceBuilder builder(physical);
    auto built = builder.build();
    if (!built) {
        return fail(ErrorCode::GraphicsApi, "Could not create the Vulkan device: {}",
                    vkb_error(built.error(), built.vk_result()));
    }
    device = *built;
    volkLoadDevice(device.device); // direct calls into the driver, no dispatch overhead

    auto queue = device.get_queue(vkb::QueueType::graphics);
    auto family = device.get_queue_index(vkb::QueueType::graphics);
    if (!queue || !family) {
        return fail(ErrorCode::Unsupported, "The GPU has no graphics queue");
    }
    graphics = {.queue = *queue, .family = *family};

    if (surface != VK_NULL_HANDLE) {
        auto present_queue = device.get_queue(vkb::QueueType::present);
        auto present_family = device.get_queue_index(vkb::QueueType::present);
        if (!present_queue || !present_family) {
            return fail(ErrorCode::Unsupported, "The GPU cannot present to the window");
        }
        present = {.queue = *present_queue, .family = *present_family};
    }
    return {};
}

Result<void> Device::Impl::create_allocator() {
    VmaAllocatorCreateInfo info{};
    info.physicalDevice = physical.physical_device;
    info.device = device.device;
    info.instance = instance.instance;
    info.vulkanApiVersion = required_api_version;
    info.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    if (physical.is_extension_present(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)) {
        info.flags |= VMA_ALLOCATOR_CREATE_EXT_MEMORY_BUDGET_BIT;
    }

    VmaVulkanFunctions functions{};
    if (const VkResult result = vmaImportVulkanFunctionsFromVolk(&info, &functions);
        result != VK_SUCCESS) {
        return vk_fail("vmaImportVulkanFunctionsFromVolk", result);
    }
    info.pVulkanFunctions = &functions;
    if (const VkResult result = vmaCreateAllocator(&info, &allocator); result != VK_SUCCESS) {
        return vk_fail("vmaCreateAllocator", result);
    }
    return {};
}

Result<Device> Device::create(const DeviceDesc& desc) {
    if (const VkResult result = volkInitialize(); result != VK_SUCCESS) {
        return fail(ErrorCode::Unsupported,
                    "Vulkan is not available: no Vulkan loader was found. Install or update "
                    "the graphics driver.");
    }
    if (const u32 loader = volkGetInstanceVersion(); loader < required_api_version) {
        return fail(ErrorCode::Unsupported, "The Vulkan loader is version {}; {} is required",
                    format_api_version(loader), format_api_version(required_api_version));
    }

    auto impl = std::make_unique<Impl>();
    if (auto step = impl->create_instance(desc); !step) {
        return std::unexpected(step.error());
    }
    if (auto step = impl->choose_physical_device(desc); !step) {
        return std::unexpected(step.error());
    }
    if (auto step = impl->create_device(); !step) {
        return std::unexpected(step.error());
    }
    if (auto step = impl->create_allocator(); !step) {
        return std::unexpected(step.error());
    }

    Device result(std::move(impl));
    result.set_debug_name(result.device(), "Plato device");
    result.set_debug_name(result.graphics_queue().queue, "Graphics queue");
    PLATO_LOG_INFO("Vulkan device ready on {} (driver Vulkan {}, graphics queue family {}, {})",
                   result.gpu().name, format_api_version(result.properties().apiVersion),
                   result.graphics_queue().family,
                   result.ray_query() ? "traces rays" : "no ray queries");
    return result;
}

Device::Device(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
Device::~Device() = default;
Device::Device(Device&& other) noexcept = default;
Device& Device::operator=(Device&& other) noexcept = default;

VkInstance Device::instance() const noexcept {
    return impl_->instance.instance;
}
VkPhysicalDevice Device::physical_device() const noexcept {
    return impl_->physical.physical_device;
}
VkDevice Device::device() const noexcept {
    return impl_->device.device;
}
VkSurfaceKHR Device::surface() const noexcept {
    return impl_->surface;
}
VmaAllocatorHandle Device::allocator() const noexcept {
    return impl_->allocator;
}
const QueueInfo& Device::graphics_queue() const noexcept {
    return impl_->graphics;
}
const QueueInfo& Device::present_queue() const noexcept {
    return impl_->present;
}
const VkPhysicalDeviceProperties& Device::properties() const noexcept {
    return impl_->physical.properties;
}
std::span<const GpuInfo> Device::gpus() const noexcept {
    return impl_->gpus;
}
bool Device::block_compression() const noexcept {
    return impl_->block_compression;
}
bool Device::ray_query() const noexcept {
    return impl_->ray_query;
}
VkBufferUsageFlags Device::build_input_usage() const noexcept {
    if (!impl_->ray_query) {
        return 0;
    }
    return VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
}
u32 Device::scratch_alignment() const noexcept {
    return impl_->scratch_alignment;
}
const GpuInfo& Device::gpu() const noexcept {
    return impl_->gpus[impl_->gpu_index];
}
bool Device::validation_enabled() const noexcept {
    return impl_->validation;
}
bool Device::debug_utils_enabled() const noexcept {
    return impl_->debug_utils;
}
ValidationCounts Device::validation_counts() const noexcept {
    return {.errors = impl_->messages.errors.load(std::memory_order_relaxed),
            .warnings = impl_->messages.warnings.load(std::memory_order_relaxed)};
}

void Device::set_debug_name(VkObjectType type, u64 handle, std::string_view name) const {
    if (!impl_->debug_utils || vkSetDebugUtilsObjectNameEXT == nullptr || handle == 0) {
        return;
    }
    const std::string terminated(name);
    VkDebugUtilsObjectNameInfoEXT info{};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
    info.objectType = type;
    info.objectHandle = handle;
    info.pObjectName = terminated.c_str();
    vkSetDebugUtilsObjectNameEXT(impl_->device.device, &info);
}

void Device::begin_label(VkCommandBuffer cmd, std::string_view name) const {
    if (!impl_->debug_utils || vkCmdBeginDebugUtilsLabelEXT == nullptr) {
        return;
    }
    const std::string terminated(name);
    VkDebugUtilsLabelEXT label{};
    label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
    label.pLabelName = terminated.c_str();
    vkCmdBeginDebugUtilsLabelEXT(cmd, &label);
}

void Device::end_label(VkCommandBuffer cmd) const {
    if (!impl_->debug_utils || vkCmdEndDebugUtilsLabelEXT == nullptr) {
        return;
    }
    vkCmdEndDebugUtilsLabelEXT(cmd);
}

void Device::set_frame_index(u32 frame) const noexcept {
    vmaSetCurrentFrameIndex(impl_->allocator, frame);
}

std::vector<MemoryHeapStats> Device::memory_heaps() const {
    const VkPhysicalDeviceMemoryProperties* properties = nullptr;
    vmaGetMemoryProperties(impl_->allocator, &properties);
    std::vector<VmaBudget> budgets(properties->memoryHeapCount);
    vmaGetHeapBudgets(impl_->allocator, budgets.data());

    std::vector<MemoryHeapStats> heaps;
    heaps.reserve(properties->memoryHeapCount);
    for (u32 i = 0; i < properties->memoryHeapCount; ++i) {
        const VkMemoryHeap& heap = properties->memoryHeaps[i];
        const VmaBudget& budget = budgets[i];
        heaps.push_back({.size = heap.size,
                         .budget = budget.budget,
                         .usage = budget.usage,
                         .allocated_bytes = budget.statistics.blockBytes,
                         .used_bytes = budget.statistics.allocationBytes,
                         .allocations = budget.statistics.allocationCount,
                         .device_local = (heap.flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0});
    }
    return heaps;
}

void Device::wait_idle() const noexcept {
    if (impl_ && impl_->device.device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(impl_->device.device);
    }
}

} // namespace plato::rhi
