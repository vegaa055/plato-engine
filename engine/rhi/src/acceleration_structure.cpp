#include <plato/rhi/acceleration_structure.hpp>
#include <plato/rhi/device.hpp>

#include <utility>
#include <vector>

namespace plato::rhi {

AccelerationInput AccelerationInput::triangles(const TriangleInput& input,
                                               bool fast_build) noexcept {
    AccelerationInput made;
    made.flags_ = fast_build ? VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR
                             : VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    made.count_ = input.triangle_count;
    made.geometry_.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    made.geometry_.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    made.geometry_.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    VkAccelerationStructureGeometryTrianglesDataKHR& data = made.geometry_.geometry.triangles;
    data = {};
    data.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    data.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    data.vertexData.deviceAddress = input.vertices;
    data.vertexStride = input.vertex_stride;
    data.maxVertex = input.vertex_count > 0 ? input.vertex_count - 1 : 0;
    data.indexType = VK_INDEX_TYPE_UINT32;
    data.indexData.deviceAddress = input.indices;
    return made;
}

AccelerationInput AccelerationInput::boxes(VkDeviceAddress boxes, u32 count) noexcept {
    AccelerationInput made;
    made.flags_ = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    made.count_ = count;
    made.geometry_.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    made.geometry_.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
    VkAccelerationStructureGeometryAabbsDataKHR& data = made.geometry_.geometry.aabbs;
    data = {};
    data.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
    data.data.deviceAddress = boxes;
    data.stride = sizeof(VkAabbPositionsKHR);
    return made;
}

AccelerationInput AccelerationInput::instances(VkDeviceAddress instances, u32 count) noexcept {
    AccelerationInput made;
    made.type_ = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    made.flags_ = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    made.count_ = count;
    made.geometry_.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    made.geometry_.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    VkAccelerationStructureGeometryInstancesDataKHR& data = made.geometry_.geometry.instances;
    data = {};
    data.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    data.data.deviceAddress = instances;
    return made;
}

VkAccelerationStructureBuildGeometryInfoKHR AccelerationInput::info() const noexcept {
    VkAccelerationStructureBuildGeometryInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    info.type = type_;
    info.flags = flags_;
    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.geometryCount = 1;
    info.pGeometries = &geometry_;
    return info;
}

AccelerationSizes AccelerationInput::sizes(const Device& device) const {
    const VkAccelerationStructureBuildGeometryInfoKHR build = info();
    VkAccelerationStructureBuildSizesInfoKHR sizes{};
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    vkGetAccelerationStructureBuildSizesKHR(
        device.device(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, &count_, &sizes);
    return {.structure = sizes.accelerationStructureSize, .scratch = sizes.buildScratchSize};
}

Result<AccelerationStructure> AccelerationStructure::create(const Device& device,
                                                            const AccelerationStructureDesc& desc) {
    if (!device.ray_query()) {
        return fail(ErrorCode::Unsupported, "acceleration structure '{}': this GPU traces no rays",
                    desc.name);
    }
    VkAccelerationStructureCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    info.buffer = desc.buffer;
    info.offset = desc.offset;
    info.size = desc.size;
    info.type = desc.type;
    AccelerationStructure made;
    made.device_ = device.device();
    made.size_ = desc.size;
    if (const VkResult r =
            vkCreateAccelerationStructureKHR(made.device_, &info, nullptr, &made.handle_);
        r != VK_SUCCESS) {
        return vk_fail("vkCreateAccelerationStructureKHR", r);
    }
    device.set_debug_name(made.handle_, desc.name);
    VkAccelerationStructureDeviceAddressInfoKHR address{};
    address.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
    address.accelerationStructure = made.handle_;
    made.address_ = vkGetAccelerationStructureDeviceAddressKHR(made.device_, &address);
    return made;
}

AccelerationStructure::~AccelerationStructure() {
    destroy();
}

AccelerationStructure::AccelerationStructure(AccelerationStructure&& other) noexcept
    : device_(std::exchange(other.device_, VK_NULL_HANDLE))
    , handle_(std::exchange(other.handle_, VK_NULL_HANDLE))
    , address_(std::exchange(other.address_, 0))
    , size_(std::exchange(other.size_, 0)) {}

AccelerationStructure& AccelerationStructure::operator=(AccelerationStructure&& other) noexcept {
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        handle_ = std::exchange(other.handle_, VK_NULL_HANDLE);
        address_ = std::exchange(other.address_, 0);
        size_ = std::exchange(other.size_, 0);
    }
    return *this;
}

void AccelerationStructure::destroy() noexcept {
    if (handle_ != VK_NULL_HANDLE) {
        vkDestroyAccelerationStructureKHR(device_, handle_, nullptr);
        handle_ = VK_NULL_HANDLE;
    }
}

void build_acceleration(VkCommandBuffer cmd, std::span<const AccelerationBuild> builds) {
    if (builds.empty()) {
        return;
    }
    std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
    std::vector<const VkAccelerationStructureBuildRangeInfoKHR*> range_of;
    infos.reserve(builds.size());
    ranges.reserve(builds.size());
    range_of.reserve(builds.size());
    for (const AccelerationBuild& build : builds) {
        VkAccelerationStructureBuildGeometryInfoKHR info = build.input.info();
        info.dstAccelerationStructure = build.target;
        info.scratchData.deviceAddress = build.scratch;
        infos.push_back(info);
        ranges.push_back({.primitiveCount = build.input.count(),
                          .primitiveOffset = 0,
                          .firstVertex = 0,
                          .transformOffset = 0});
        range_of.push_back(&ranges.back());
    }
    vkCmdBuildAccelerationStructuresKHR(cmd, static_cast<u32>(infos.size()), infos.data(),
                                        range_of.data());
}

void after_acceleration_build(VkCommandBuffer cmd) {
    VkMemoryBarrier2 built{};
    built.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    built.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    built.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    built.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    built.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                          VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &built;
    vkCmdPipelineBarrier2(cmd, &dependency);
}

} // namespace plato::rhi
