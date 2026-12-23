// GPU buffers and images, allocated with VMA.
//
// Memory kinds, by who writes and who reads:
//   GpuOnly   device-local; filled by copies (StagingUploader) or by the GPU itself.
//   Upload    host-visible, persistently mapped, written sequentially by the CPU
//             (staging buffers, per-frame constants).
//   Dynamic   the same, for what the GPU reads many times: in its own memory if it can be
//             (the CPU must not read it back). Written anew every frame.
//   Readback  host-visible, persistently mapped, cached for CPU reads (GPU -> CPU).
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/vulkan.hpp>

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

struct VmaAllocator_T;  // NOLINT(readability-identifier-naming): VMA's own names
struct VmaAllocation_T; // NOLINT(readability-identifier-naming)

namespace plato::rhi {

class Device;

enum class MemoryUsage : u8 { GpuOnly, Upload, Dynamic, Readback };

struct BufferDesc {
    std::string_view name;
    u64 size = 0;
    VkBufferUsageFlags usage = 0;
    MemoryUsage memory = MemoryUsage::GpuOnly;
};

/// A VkBuffer and its memory. Move-only; frees both.
class Buffer {
public:
    [[nodiscard]] static Result<Buffer> create(const Device& device, const BufferDesc& desc);

    Buffer() = default;
    ~Buffer();
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    Buffer(Buffer&& other) noexcept;
    Buffer& operator=(Buffer&& other) noexcept;

    [[nodiscard]] VkBuffer handle() const noexcept { return buffer_; }
    [[nodiscard]] u64 size() const noexcept { return size_; }
    /// The mapped bytes of an Upload, Dynamic or Readback buffer (coherent: no flushes needed);
    /// empty for GpuOnly.
    [[nodiscard]] std::span<std::byte> mapped() const noexcept { return mapped_; }
    /// The buffer's GPU address (shaders read it through a pointer), for buffers
    /// created with VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT; 0 otherwise.
    [[nodiscard]] VkDeviceAddress device_address() const noexcept { return address_; }
    [[nodiscard]] explicit operator bool() const noexcept { return buffer_ != VK_NULL_HANDLE; }

private:
    void destroy() noexcept;

    VmaAllocator_T* allocator_ = nullptr;
    VmaAllocation_T* allocation_ = nullptr;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    u64 size_ = 0;
    std::span<std::byte> mapped_{};
    VkDeviceAddress address_ = 0;
};

struct ImageDesc {
    std::string_view name;
    VkExtent2D extent{};
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageUsageFlags usage = 0;
    /// COLOR, DEPTH (and STENCIL): what the default view covers.
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    /// Array layers. Above 1 the default view is a 2D array (a cube when `cube`), and
    /// every layer gets a 2D view of its own as well, to render into.
    u32 layers = 1;
    /// A cube map: 6 layers (+x, -x, +y, -y, +z, -z), the default view a cube.
    bool cube = false;
    /// Mip levels, each half the size of the one before. The default view covers them all;
    /// layer_view() gives one, to render into. Nothing fills them by itself.
    u32 mips = 1;
    /// Above 1: a volume, this deep (a 3D image: one layer, one mip).
    u32 depth = 1;
};

/// Device memory that images take turns in (Image::create_in): an image in it holds what was
/// drawn into it only until another one in the same memory is written. It must outlive them.
/// Move-only.
class ImageMemory {
public:
    /// `needs`: as Image::memory_needs gives them, or the most of several images'.
    [[nodiscard]] static Result<ImageMemory> create(const Device& device, std::string_view name,
                                                    const VkMemoryRequirements& needs);

    ImageMemory() = default;
    ~ImageMemory();
    ImageMemory(const ImageMemory&) = delete;
    ImageMemory& operator=(const ImageMemory&) = delete;
    ImageMemory(ImageMemory&& other) noexcept;
    ImageMemory& operator=(ImageMemory&& other) noexcept;

    [[nodiscard]] VmaAllocation_T* handle() const noexcept { return allocation_; }
    [[nodiscard]] explicit operator bool() const noexcept { return allocation_ != nullptr; }

private:
    void destroy() noexcept;

    VmaAllocator_T* allocator_ = nullptr;
    VmaAllocation_T* allocation_ = nullptr;
};

/// A device-local image (2D: one layer, an array of them, or a cube, mips or none; or 3D) and
/// views of it. Move-only.
class Image {
public:
    [[nodiscard]] static Result<Image> create(const Device& device, const ImageDesc& desc);
    /// The same in `memory`, from its start, together with whatever else is there.
    [[nodiscard]] static Result<Image> create_in(const Device& device, const ImageDesc& desc,
                                                 const ImageMemory& memory);
    /// The size, alignment and types of memory such an image needs.
    [[nodiscard]] static Result<VkMemoryRequirements> memory_needs(const Device& device,
                                                                   const ImageDesc& desc);

    Image() = default;
    ~Image();
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;
    Image(Image&& other) noexcept;
    Image& operator=(Image&& other) noexcept;

    [[nodiscard]] VkImage handle() const noexcept { return image_; }
    /// The whole image: 2D, 2D array, cube, or 3D.
    [[nodiscard]] VkImageView view() const noexcept { return view_; }
    /// One layer's mip as a 2D image (`layer` < layers(), `mip` < mips()). For an image
    /// with one of each, or one that is only read, view().
    [[nodiscard]] VkImageView layer_view(u32 layer, u32 mip = 0) const noexcept {
        return layer_views_.empty() ? view_ : layer_views_[mip * layers_ + layer];
    }
    [[nodiscard]] u32 layers() const noexcept { return layers_; }
    [[nodiscard]] u32 mips() const noexcept { return mips_; }
    [[nodiscard]] VkFormat format() const noexcept { return format_; }
    [[nodiscard]] VkExtent2D extent() const noexcept { return extent_; }
    [[nodiscard]] VkImageAspectFlags aspect() const noexcept { return aspect_; }
    [[nodiscard]] explicit operator bool() const noexcept { return image_ != VK_NULL_HANDLE; }

private:
    [[nodiscard]] static Result<Image> make(const Device& device, const ImageDesc& desc,
                                            const ImageMemory* memory);
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator_T* allocator_ = nullptr;
    VmaAllocation_T* allocation_ = nullptr; ///< null in an ImageMemory
    VkImage image_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE;
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    VkExtent2D extent_{};
    VkImageAspectFlags aspect_ = 0;
    u32 layers_ = 1;
    u32 mips_ = 1;
    std::vector<VkImageView> layer_views_;
};

} // namespace plato::rhi
