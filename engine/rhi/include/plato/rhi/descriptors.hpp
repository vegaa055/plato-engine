// Samplers and descriptor sets: how shaders reach images.
//
// Buffers are reached through device addresses in push constants; images need
// descriptors. A pass that samples an image makes a DescriptorSetLayout describing its
// bindings exactly as the shader declares them (type, count, stages), allocates a set
// from a DescriptorPool, and writes the image into it with write_image(). Pipelines
// get their own layouts from shader reflection; Vulkan treats two identically defined
// set layouts as the same, so the pass's set binds to them (a mismatch is a validation
// error at bind time).
//
//   auto sampler = Sampler::create(device, {.name = "Shadow", .compare = true}).value();
//   const VkDescriptorSetLayoutBinding binding{.binding = 0,
//       .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
//       .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT};
//   auto layout = DescriptorSetLayout::create(device, "Shadow set", {&binding, 1}).value();
//   auto pool = DescriptorPool::create(device, "Shadow sets", 1,
//       {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}}).value();
//   const VkDescriptorSet set = pool.allocate(layout, "Shadow map").value();
//   write_image(device, set, 0, image.view(), sampler.handle(),
//               VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/vulkan.hpp>

#include <span>
#include <string_view>
#include <utility>

namespace plato::rhi {

class Device;

struct SamplerDesc {
    std::string_view name;
    VkFilter filter = VK_FILTER_LINEAR;
    VkSamplerAddressMode address = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    /// A comparison (shadow) sampler: sampling returns how much of the footprint
    /// passes `compare_op` against the reference, filtered. Reverse-Z: GREATER_OR_EQUAL
    /// is "the reference is at least as near the light", so lit.
    bool compare = false;
    VkCompareOp compare_op = VK_COMPARE_OP_GREATER_OR_EQUAL;
    /// What clamp-to-border returns past the edge (address = CLAMP_TO_BORDER).
    VkBorderColor border = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    /// Reads an image's mips, blending between two; else only the first one.
    bool mips = false;
    /// Above 1: up to this many samples along the way a surface tilts away (what the GPU
    /// allows, if that is less), so that it stays sharp at a glancing angle.
    f32 anisotropy = 1.0F;
};

/// Move-only.
class Sampler {
public:
    [[nodiscard]] static Result<Sampler> create(const Device& device, const SamplerDesc& desc);

    Sampler() = default;
    ~Sampler();
    Sampler(const Sampler&) = delete;
    Sampler& operator=(const Sampler&) = delete;
    Sampler(Sampler&& other) noexcept;
    Sampler& operator=(Sampler&& other) noexcept;

    [[nodiscard]] VkSampler handle() const noexcept { return sampler_; }
    [[nodiscard]] explicit operator bool() const noexcept { return sampler_ != VK_NULL_HANDLE; }

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
};

/// Move-only.
class DescriptorSetLayout {
public:
    /// `flags`: none, or one for each binding. A set with a binding that is updated after it is
    /// bound comes from a pool made for that.
    [[nodiscard]] static Result<DescriptorSetLayout>
    create(const Device& device, std::string_view name,
           std::span<const VkDescriptorSetLayoutBinding> bindings,
           std::span<const VkDescriptorBindingFlags> flags = {});

    DescriptorSetLayout() = default;
    ~DescriptorSetLayout();
    DescriptorSetLayout(const DescriptorSetLayout&) = delete;
    DescriptorSetLayout& operator=(const DescriptorSetLayout&) = delete;
    DescriptorSetLayout(DescriptorSetLayout&& other) noexcept;
    DescriptorSetLayout& operator=(DescriptorSetLayout&& other) noexcept;

    [[nodiscard]] VkDescriptorSetLayout handle() const noexcept { return layout_; }
    /// Hands it over: destroying it is the caller's now.
    [[nodiscard]] VkDescriptorSetLayout release() noexcept {
        return std::exchange(layout_, VK_NULL_HANDLE);
    }

private:
    VkDevice device_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
};

/// Sets live until the pool is reset or goes (they are never freed one by one). Move-only.
class DescriptorPool {
public:
    [[nodiscard]] static Result<DescriptorPool> create(const Device& device, std::string_view name,
                                                       u32 max_sets,
                                                       std::span<const VkDescriptorPoolSize> sizes,
                                                       VkDescriptorPoolCreateFlags flags = 0);

    DescriptorPool() = default;
    ~DescriptorPool();
    DescriptorPool(const DescriptorPool&) = delete;
    DescriptorPool& operator=(const DescriptorPool&) = delete;
    DescriptorPool(DescriptorPool&& other) noexcept;
    DescriptorPool& operator=(DescriptorPool&& other) noexcept;

    /// Fails when the pool is out of sets or descriptors.
    [[nodiscard]] Result<VkDescriptorSet> allocate(const DescriptorSetLayout& layout,
                                                   std::string_view name);
    [[nodiscard]] Result<VkDescriptorSet> allocate(VkDescriptorSetLayout layout,
                                                   std::string_view name);
    /// Takes back every set. The GPU must be done with them.
    void reset() noexcept;
    [[nodiscard]] VkDescriptorPool handle() const noexcept { return pool_; }

private:
    const Device* owner_ = nullptr;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
};

/// Point `binding` of `set` at an image and sampler (a combined image sampler), seen in
/// `layout` by the shaders. The set must not be in use by the GPU.
void write_image(const Device& device, VkDescriptorSet set, u32 binding, VkImageView view,
                 VkSampler sampler, VkImageLayout layout);
/// Point `binding`'s `element` (0 unless it is an array) at an image that shaders read and
/// write by texel (a storage image), in the GENERAL layout.
void write_storage_image(const Device& device, VkDescriptorSet set, u32 binding, u32 element,
                         VkImageView view);

} // namespace plato::rhi
