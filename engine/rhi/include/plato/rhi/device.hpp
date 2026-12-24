// Device: the Vulkan instance, the chosen GPU, the logical device, its queues and the
// GPU memory allocator. One per program; everything else in the renderer borrows it.
//
// Creation does, in order:
//   1. load the Vulkan loader (volk)            - fails cleanly if Vulkan is missing
//   2. create the instance, with the validation layer and a debug messenger when asked
//   3. create the window surface (unless headless)
//   4. list every GPU, mark which meet Plato's requirements, choose one (gpu_selection)
//   5. create the device with the required Vulkan 1.3 features, get the queues
//   6. create the VMA allocator
//
// Validation messages go to the Plato log and are counted, so a test or smoke run can
// fail on any validation error.
#pragma once

#include <plato/core/types.hpp>
#include <plato/rhi/gpu_selection.hpp>
#include <plato/rhi/vulkan.hpp>

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct VmaAllocator_T; // NOLINT(readability-identifier-naming): VMA's own name

namespace plato {
class Window;
}

namespace plato::rhi {

using VmaAllocatorHandle = VmaAllocator_T*;

/// One memory heap: what the whole process uses of it, what the OS lets it use, and
/// what this device's allocator holds. Usage and budget come from VK_EXT_memory_budget
/// when the driver has it, otherwise they are estimates.
struct MemoryHeapStats {
    u64 size = 0;            ///< Physical size of the heap.
    u64 budget = 0;          ///< How much this process can use before trouble.
    u64 usage = 0;           ///< How much this process uses (all allocators).
    u64 allocated_bytes = 0; ///< In this allocator's blocks.
    u64 used_bytes = 0;      ///< In live allocations inside those blocks.
    u32 allocations = 0;
    bool device_local = false;
};

struct DeviceDesc {
    std::string app_name = "Plato";
    /// Draw to this window. Null creates a headless device (compute, offscreen, tests).
    const Window* window = nullptr;
    /// Enable the Khronos validation layer if it is installed (it ships with the Vulkan
    /// SDK). Missing layers are a warning, not an error.
    bool validation = false;
    /// With validation, also run synchronization validation: it catches missing or wrong
    /// barriers, the hardest Vulkan bugs to find otherwise. Costs more CPU time in
    /// heavy scenes; turn it off if a validated build gets too slow.
    bool synchronization_validation = true;
    GpuPreference gpu{};
    /// Trace rays if the GPU can (Device::ray_query). False: as if it could not.
    bool ray_query = true;
};

struct QueueInfo {
    VkQueue queue = VK_NULL_HANDLE;
    u32 family = 0;
};

/// Counts of validation-layer messages since the device was created.
struct ValidationCounts {
    u64 errors = 0;
    u64 warnings = 0;
};

class Device {
public:
    [[nodiscard]] static Result<Device> create(const DeviceDesc& desc);

    ~Device();
    Device(Device&& other) noexcept;
    Device& operator=(Device&& other) noexcept;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    [[nodiscard]] VkInstance instance() const noexcept;
    [[nodiscard]] VkPhysicalDevice physical_device() const noexcept;
    [[nodiscard]] VkDevice device() const noexcept;
    /// VK_NULL_HANDLE for a headless device.
    [[nodiscard]] VkSurfaceKHR surface() const noexcept;
    [[nodiscard]] VmaAllocatorHandle allocator() const noexcept;

    [[nodiscard]] const QueueInfo& graphics_queue() const noexcept;
    /// Same as the graphics queue on almost all hardware. Invalid when headless.
    [[nodiscard]] const QueueInfo& present_queue() const noexcept;

    [[nodiscard]] const VkPhysicalDeviceProperties& properties() const noexcept;
    /// Every GPU found, in driver order, with whether it was suitable.
    [[nodiscard]] std::span<const GpuInfo> gpus() const noexcept;
    [[nodiscard]] const GpuInfo& gpu() const noexcept;
    /// Whether images may have BC formats (BC5 and BC7 among them).
    [[nodiscard]] bool block_compression() const noexcept;
    /// Whether shaders may trace rays (VK_KHR_ray_query), through acceleration structures
    /// (acceleration_structure.hpp). Shaders that do cannot be used without it.
    [[nodiscard]] bool ray_query() const noexcept;
    /// The usage of buffers that acceleration structures are built from; 0 without ray_query().
    [[nodiscard]] VkBufferUsageFlags build_input_usage() const noexcept;
    /// Of the memory that acceleration structures are built with; 1 without ray_query().
    [[nodiscard]] u32 scratch_alignment() const noexcept;

    [[nodiscard]] bool validation_enabled() const noexcept;
    [[nodiscard]] bool debug_utils_enabled() const noexcept;
    [[nodiscard]] ValidationCounts validation_counts() const noexcept;

    /// Name an object for validation messages, RenderDoc and other tools. A no-op
    /// without VK_EXT_debug_utils.
    template <VulkanHandle Handle>
    void set_debug_name(Handle handle, std::string_view name) const {
        set_debug_name(ObjectType<Handle>::value, reinterpret_cast<u64>(handle), name);
    }
    void set_debug_name(VkObjectType type, u64 handle, std::string_view name) const;

    /// Open a labelled region of `cmd`, shown by RenderDoc, Nsight and validation
    /// messages; regions nest. Close with end_label. No-ops without VK_EXT_debug_utils.
    void begin_label(VkCommandBuffer cmd, std::string_view name) const;
    void end_label(VkCommandBuffer cmd) const;

    /// GPU memory, one entry per Vulkan memory heap.
    [[nodiscard]] std::vector<MemoryHeapStats> memory_heaps() const;
    /// Tell the allocator a new frame started; it refreshes its budget numbers then.
    void set_frame_index(u32 frame) const noexcept;

    /// Block until the GPU has finished all submitted work.
    void wait_idle() const noexcept;

private:
    struct Impl;
    explicit Device(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace plato::rhi
