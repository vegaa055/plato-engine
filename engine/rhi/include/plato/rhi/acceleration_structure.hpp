// Acceleration structures: what rays are traced through (VK_KHR_acceleration_structure). Only
// on devices with ray queries (Device::ray_query).
//
// A bottom one holds triangles or boxes, a top one instances of those. Each is built on the GPU,
// from data that is read by address, into a piece of a buffer that must have
// VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR:
//
//   const auto what = AccelerationInput::triangles({.vertices = ..., .indices = ...});
//   const AccelerationSizes sizes = what.sizes(device);
//   const BufferRange range = heap.allocate(sizes.structure, AccelerationStructure::alignment);
//   auto structure = AccelerationStructure::create(device, {.type = what.type(), ...});
//   build_acceleration(cmd, builds);   // any number at once: each has its own scratch memory
//
// What reads one waits for the build: at the stage ACCELERATION_STRUCTURE_BUILD with the access
// ACCELERATION_STRUCTURE_WRITE (after_acceleration_build does it for a build after a build).
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/vulkan.hpp>

#include <span>
#include <string_view>

namespace plato::rhi {

class Device;

struct TriangleInput {
    VkDeviceAddress vertices = 0; ///< each begins with its position, three floats
    u32 vertex_count = 0;
    u32 vertex_stride = 0;
    VkDeviceAddress indices = 0; ///< u32
    u32 triangle_count = 0;
};

struct AccelerationSizes {
    u64 structure = 0;
    u64 scratch = 0;
};

/// What a structure is built from.
class AccelerationInput {
public:
    /// `fast_build`: for one that is used once or twice; the rest are made to be traced fast.
    [[nodiscard]] static AccelerationInput triangles(const TriangleInput& input,
                                                     bool fast_build = false) noexcept;
    /// `boxes`: VkAabbPositionsKHR. A shader says where a ray hits what is in them.
    [[nodiscard]] static AccelerationInput boxes(VkDeviceAddress boxes, u32 count) noexcept;
    /// `instances`: VkAccelerationStructureInstanceKHR, on 16 bytes. Makes a top structure.
    [[nodiscard]] static AccelerationInput instances(VkDeviceAddress instances, u32 count) noexcept;

    [[nodiscard]] VkAccelerationStructureTypeKHR type() const noexcept { return type_; }
    [[nodiscard]] u32 count() const noexcept { return count_; }
    /// What building it takes. For as many triangles, boxes or instances, or fewer.
    [[nodiscard]] AccelerationSizes sizes(const Device& device) const;

private:
    friend void build_acceleration(VkCommandBuffer cmd,
                                   std::span<const struct AccelerationBuild> builds);
    [[nodiscard]] VkAccelerationStructureBuildGeometryInfoKHR info() const noexcept;

    VkAccelerationStructureTypeKHR type_ = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    VkBuildAccelerationStructureFlagsKHR flags_ = 0;
    VkAccelerationStructureGeometryKHR geometry_{};
    u32 count_ = 0;
};

struct AccelerationStructureDesc {
    std::string_view name;
    VkAccelerationStructureTypeKHR type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    VkBuffer buffer = VK_NULL_HANDLE;
    u64 offset = 0; ///< a multiple of AccelerationStructure::alignment
    u64 size = 0;   ///< AccelerationSizes::structure, or more
};

/// Move-only. Does not own the memory it is in. The GPU must be done with it when it goes.
class AccelerationStructure {
public:
    static constexpr u64 alignment = 256;

    [[nodiscard]] static Result<AccelerationStructure>
    create(const Device& device, const AccelerationStructureDesc& desc);

    AccelerationStructure() = default;
    ~AccelerationStructure();
    AccelerationStructure(const AccelerationStructure&) = delete;
    AccelerationStructure& operator=(const AccelerationStructure&) = delete;
    AccelerationStructure(AccelerationStructure&& other) noexcept;
    AccelerationStructure& operator=(AccelerationStructure&& other) noexcept;

    [[nodiscard]] VkAccelerationStructureKHR handle() const noexcept { return handle_; }
    /// What instances of it, or shaders, name it by.
    [[nodiscard]] VkDeviceAddress address() const noexcept { return address_; }
    [[nodiscard]] u64 size() const noexcept { return size_; }

private:
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkAccelerationStructureKHR handle_ = VK_NULL_HANDLE;
    VkDeviceAddress address_ = 0;
    u64 size_ = 0;
};

struct AccelerationBuild {
    AccelerationInput input;
    VkAccelerationStructureKHR target = VK_NULL_HANDLE; ///< what it held is lost
    /// AccelerationSizes::scratch bytes of a storage buffer, on Device::scratch_alignment().
    /// No other build of the same call may use it.
    VkDeviceAddress scratch = 0;
};

/// Outside of rendering. None may need another's result.
void build_acceleration(VkCommandBuffer cmd, std::span<const AccelerationBuild> builds);

/// Has builds after it wait for those before it: for their results, and their scratch memory.
void after_acceleration_build(VkCommandBuffer cmd);

} // namespace plato::rhi
