#include <plato/rhi/buffer.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <format>
#include <string>
#include <utility>

#include "vma.hpp"

namespace plato::rhi {

Result<Buffer> Buffer::create(const Device& device, const BufferDesc& desc) {
    if (desc.size == 0) {
        return fail(ErrorCode::InvalidArgument, "buffer '{}' has size 0", desc.name);
    }
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = desc.size;
    info.usage = desc.usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO;
    switch (desc.memory) {
    case MemoryUsage::GpuOnly: alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE; break;
    case MemoryUsage::Upload:
        alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                      VMA_ALLOCATION_CREATE_MAPPED_BIT;
        alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        break;
    case MemoryUsage::Dynamic:
        alloc.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                      VMA_ALLOCATION_CREATE_MAPPED_BIT;
        alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        break;
    case MemoryUsage::Readback:
        alloc.flags =
            VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        break;
    }
    if (desc.memory != MemoryUsage::GpuOnly) {
        // Coherent: writes and reads through mapped() need no flush or invalidate.
        // Every desktop GPU has coherent host-visible memory.
        alloc.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    }

    Buffer buffer;
    buffer.allocator_ = device.allocator();
    VmaAllocationInfo allocation_info{};
    if (const VkResult r = vmaCreateBuffer(buffer.allocator_, &info, &alloc, &buffer.buffer_,
                                           &buffer.allocation_, &allocation_info);
        r != VK_SUCCESS) {
        return vk_fail("vmaCreateBuffer", r);
    }
    buffer.size_ = desc.size;
    if (allocation_info.pMappedData != nullptr) {
        buffer.mapped_ = {static_cast<std::byte*>(allocation_info.pMappedData), desc.size};
    }
    if ((desc.usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0) {
        VkBufferDeviceAddressInfo address{};
        address.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
        address.buffer = buffer.buffer_;
        buffer.address_ = vkGetBufferDeviceAddress(device.device(), &address);
    }
    device.set_debug_name(buffer.buffer_, desc.name);
    return buffer;
}

Buffer::~Buffer() {
    destroy();
}

Buffer::Buffer(Buffer&& other) noexcept
    : allocator_(std::exchange(other.allocator_, nullptr))
    , allocation_(std::exchange(other.allocation_, nullptr))
    , buffer_(std::exchange(other.buffer_, VK_NULL_HANDLE))
    , size_(std::exchange(other.size_, 0))
    , mapped_(std::exchange(other.mapped_, {}))
    , address_(std::exchange(other.address_, 0)) {}

Buffer& Buffer::operator=(Buffer&& other) noexcept {
    if (this != &other) {
        destroy();
        allocator_ = std::exchange(other.allocator_, nullptr);
        allocation_ = std::exchange(other.allocation_, nullptr);
        buffer_ = std::exchange(other.buffer_, VK_NULL_HANDLE);
        size_ = std::exchange(other.size_, 0);
        mapped_ = std::exchange(other.mapped_, {});
        address_ = std::exchange(other.address_, 0);
    }
    return *this;
}

void Buffer::destroy() noexcept {
    if (buffer_ != VK_NULL_HANDLE) {
        vmaDestroyBuffer(allocator_, buffer_, allocation_);
        buffer_ = VK_NULL_HANDLE;
        allocation_ = nullptr;
        size_ = 0;
        mapped_ = {};
        address_ = 0;
    }
}

namespace {

Result<VkImageCreateInfo> image_info(const ImageDesc& desc) {
    if (desc.extent.width == 0 || desc.extent.height == 0) {
        return fail(ErrorCode::InvalidArgument, "image '{}' has zero size", desc.name);
    }
    const u32 layers = desc.cube ? 6 : desc.layers;
    if (layers == 0 || (desc.cube && desc.layers != 1 && desc.layers != 6) ||
        (desc.cube && desc.extent.width != desc.extent.height)) {
        return fail(ErrorCode::InvalidArgument,
                    "image '{}': {} layers{} (a cube has 6 square faces)", desc.name, desc.layers,
                    desc.cube ? " as a cube" : "");
    }
    if (desc.mips == 0 ||
        (std::max(desc.extent.width, desc.extent.height) >> (desc.mips - 1)) == 0) {
        return fail(ErrorCode::InvalidArgument, "image '{}': {}x{} cannot have {} mips", desc.name,
                    desc.extent.width, desc.extent.height, desc.mips);
    }
    if (desc.depth == 0 || (desc.depth > 1 && (layers != 1 || desc.mips != 1))) {
        return fail(ErrorCode::InvalidArgument,
                    "image '{}': {} deep, with {} layers and {} mips (a volume has one of each)",
                    desc.name, desc.depth, layers, desc.mips);
    }
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = desc.depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = desc.format;
    info.extent = {.width = desc.extent.width, .height = desc.extent.height, .depth = desc.depth};
    info.mipLevels = desc.mips;
    info.arrayLayers = layers;
    info.flags = desc.cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = desc.usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    return info;
}

} // namespace

Result<ImageMemory> ImageMemory::create(const Device& device, std::string_view name,
                                        const VkMemoryRequirements& needs) {
    VmaAllocationCreateInfo alloc{};
    alloc.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT | VMA_ALLOCATION_CREATE_CAN_ALIAS_BIT;
    alloc.preferredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    ImageMemory memory;
    memory.allocator_ = device.allocator();
    if (const VkResult r =
            vmaAllocateMemory(memory.allocator_, &needs, &alloc, &memory.allocation_, nullptr);
        r != VK_SUCCESS) {
        return vk_fail("vmaAllocateMemory", r);
    }
    vmaSetAllocationName(memory.allocator_, memory.allocation_, std::string(name).c_str());
    return memory;
}

ImageMemory::~ImageMemory() {
    destroy();
}

ImageMemory::ImageMemory(ImageMemory&& other) noexcept
    : allocator_(std::exchange(other.allocator_, nullptr))
    , allocation_(std::exchange(other.allocation_, nullptr)) {}

ImageMemory& ImageMemory::operator=(ImageMemory&& other) noexcept {
    if (this != &other) {
        destroy();
        allocator_ = std::exchange(other.allocator_, nullptr);
        allocation_ = std::exchange(other.allocation_, nullptr);
    }
    return *this;
}

void ImageMemory::destroy() noexcept {
    if (allocation_ != nullptr) {
        vmaFreeMemory(allocator_, allocation_);
        allocation_ = nullptr;
    }
}

Result<VkMemoryRequirements> Image::memory_needs(const Device& device, const ImageDesc& desc) {
    const auto info = image_info(desc);
    if (!info) {
        return std::unexpected(info.error());
    }
    VkImage image = VK_NULL_HANDLE;
    if (const VkResult r = vkCreateImage(device.device(), &*info, nullptr, &image);
        r != VK_SUCCESS) {
        return vk_fail("vkCreateImage", r);
    }
    VkMemoryRequirements needs{};
    vkGetImageMemoryRequirements(device.device(), image, &needs);
    vkDestroyImage(device.device(), image, nullptr);
    return needs;
}

Result<Image> Image::create(const Device& device, const ImageDesc& desc) {
    return make(device, desc, nullptr);
}

Result<Image> Image::create_in(const Device& device, const ImageDesc& desc,
                               const ImageMemory& memory) {
    if (!memory) {
        return fail(ErrorCode::InvalidArgument, "image '{}' was given no memory", desc.name);
    }
    return make(device, desc, &memory);
}

Result<Image> Image::make(const Device& device, const ImageDesc& desc, const ImageMemory* memory) {
    const auto info = image_info(desc);
    if (!info) {
        return std::unexpected(info.error());
    }
    const u32 layers = info->arrayLayers;
    VmaAllocationCreateInfo alloc{};
    alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    // Render targets are recreated on every resize; give them their own memory block.
    if ((desc.usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                       VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) != 0) {
        alloc.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    }

    Image image;
    image.device_ = device.device();
    image.allocator_ = device.allocator();
    if (memory != nullptr) {
        if (const VkResult r =
                vmaCreateAliasingImage(image.allocator_, memory->handle(), &*info, &image.image_);
            r != VK_SUCCESS) {
            return vk_fail("vmaCreateAliasingImage", r);
        }
    } else if (const VkResult r = vmaCreateImage(image.allocator_, &*info, &alloc, &image.image_,
                                                 &image.allocation_, nullptr);
               r != VK_SUCCESS) {
        return vk_fail("vmaCreateImage", r);
    }
    image.format_ = desc.format;
    image.extent_ = desc.extent;
    image.aspect_ = desc.aspect;
    image.layers_ = layers;
    image.mips_ = desc.mips;
    device.set_debug_name(image.image_, desc.name);

    const auto make_view = [&](VkImageViewType type, u32 mip, u32 mips, u32 first, u32 count,
                               VkImageView& out) -> Result<void> {
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = image.image_;
        view.viewType = type;
        view.format = desc.format;
        view.subresourceRange = {.aspectMask = desc.aspect,
                                 .baseMipLevel = mip,
                                 .levelCount = mips,
                                 .baseArrayLayer = first,
                                 .layerCount = count};
        if (const VkResult r = vkCreateImageView(image.device_, &view, nullptr, &out);
            r != VK_SUCCESS) {
            return vk_fail("vkCreateImageView", r);
        }
        return {};
    };
    const VkImageViewType whole = desc.cube        ? VK_IMAGE_VIEW_TYPE_CUBE
                                  : desc.depth > 1 ? VK_IMAGE_VIEW_TYPE_3D
                                  : layers > 1     ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
                                                   : VK_IMAGE_VIEW_TYPE_2D;
    if (auto made = make_view(whole, 0, desc.mips, 0, layers, image.view_); !made) {
        return std::unexpected(made.error());
    }
    device.set_debug_name(image.view_, desc.name);
    // Views of single mips and layers are for rendering or writing into them.
    constexpr VkImageUsageFlags written = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                          VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                          VK_IMAGE_USAGE_STORAGE_BIT;
    if ((layers > 1 || desc.mips > 1) && (desc.usage & written) != 0) {
        image.layer_views_.resize(usize{layers} * desc.mips, VK_NULL_HANDLE);
        for (u32 index = 0; index < image.layer_views_.size(); ++index) {
            const u32 layer = index % layers;
            const u32 mip = index / layers;
            VkImageView& out = image.layer_views_[index];
            if (auto made = make_view(VK_IMAGE_VIEW_TYPE_2D, mip, 1, layer, 1, out); !made) {
                return std::unexpected(made.error());
            }
            device.set_debug_name(
                out, desc.mips > 1 ? std::format("{} layer {} mip {}", desc.name, layer, mip)
                                   : std::format("{} layer {}", desc.name, layer));
        }
    }
    return image;
}

Image::~Image() {
    destroy();
}

Image::Image(Image&& other) noexcept
    : device_(std::exchange(other.device_, VK_NULL_HANDLE))
    , allocator_(std::exchange(other.allocator_, nullptr))
    , allocation_(std::exchange(other.allocation_, nullptr))
    , image_(std::exchange(other.image_, VK_NULL_HANDLE))
    , view_(std::exchange(other.view_, VK_NULL_HANDLE))
    , format_(other.format_)
    , extent_(other.extent_)
    , aspect_(other.aspect_)
    , layers_(other.layers_)
    , mips_(other.mips_)
    , layer_views_(std::exchange(other.layer_views_, {})) {}

Image& Image::operator=(Image&& other) noexcept {
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        allocator_ = std::exchange(other.allocator_, nullptr);
        allocation_ = std::exchange(other.allocation_, nullptr);
        image_ = std::exchange(other.image_, VK_NULL_HANDLE);
        view_ = std::exchange(other.view_, VK_NULL_HANDLE);
        format_ = other.format_;
        extent_ = other.extent_;
        aspect_ = other.aspect_;
        layers_ = other.layers_;
        mips_ = other.mips_;
        layer_views_ = std::exchange(other.layer_views_, {});
    }
    return *this;
}

void Image::destroy() noexcept {
    for (const VkImageView layer : layer_views_) {
        if (layer != VK_NULL_HANDLE) {
            vkDestroyImageView(device_, layer, nullptr);
        }
    }
    layer_views_.clear();
    if (view_ != VK_NULL_HANDLE) {
        vkDestroyImageView(device_, view_, nullptr);
        view_ = VK_NULL_HANDLE;
    }
    if (image_ != VK_NULL_HANDLE) {
        vmaDestroyImage(allocator_, image_, allocation_);
        image_ = VK_NULL_HANDLE;
        allocation_ = nullptr;
    }
}

} // namespace plato::rhi
