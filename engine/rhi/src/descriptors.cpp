#include <plato/core/assert.hpp>
#include <plato/rhi/descriptors.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <utility>

namespace plato::rhi {

// --- Sampler -------------------------------------------------------------------------

Result<Sampler> Sampler::create(const Device& device, const SamplerDesc& desc) {
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = desc.filter;
    info.minFilter = desc.filter;
    info.mipmapMode = desc.mips ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = desc.address;
    info.addressModeV = desc.address;
    info.addressModeW = desc.address;
    info.compareEnable = desc.compare ? VK_TRUE : VK_FALSE;
    info.compareOp = desc.compare_op;
    info.minLod = 0.0F;
    info.maxLod = desc.mips ? VK_LOD_CLAMP_NONE : 0.0F;
    info.borderColor = desc.border;
    if (desc.anisotropy > 1.0F) {
        info.anisotropyEnable = VK_TRUE;
        info.maxAnisotropy =
            std::min(desc.anisotropy, device.properties().limits.maxSamplerAnisotropy);
    }

    Sampler sampler;
    sampler.device_ = device.device();
    if (const VkResult r = vkCreateSampler(sampler.device_, &info, nullptr, &sampler.sampler_);
        r != VK_SUCCESS) {
        return vk_fail("vkCreateSampler", r);
    }
    device.set_debug_name(sampler.sampler_, desc.name);
    return sampler;
}

Sampler::~Sampler() {
    if (sampler_ != VK_NULL_HANDLE) {
        vkDestroySampler(device_, sampler_, nullptr);
    }
}

Sampler::Sampler(Sampler&& other) noexcept
    : device_(std::exchange(other.device_, VK_NULL_HANDLE))
    , sampler_(std::exchange(other.sampler_, VK_NULL_HANDLE)) {}

Sampler& Sampler::operator=(Sampler&& other) noexcept {
    if (this != &other) {
        if (sampler_ != VK_NULL_HANDLE) {
            vkDestroySampler(device_, sampler_, nullptr);
        }
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        sampler_ = std::exchange(other.sampler_, VK_NULL_HANDLE);
    }
    return *this;
}

// --- DescriptorSetLayout -------------------------------------------------------------

Result<DescriptorSetLayout>
DescriptorSetLayout::create(const Device& device, std::string_view name,
                            std::span<const VkDescriptorSetLayoutBinding> bindings,
                            std::span<const VkDescriptorBindingFlags> flags) {
    PLATO_ASSERT(flags.empty() || flags.size() == bindings.size());
    VkDescriptorSetLayoutBindingFlagsCreateInfo flags_info{};
    flags_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
    flags_info.bindingCount = static_cast<u32>(flags.size());
    flags_info.pBindingFlags = flags.data();
    VkDescriptorSetLayoutCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.bindingCount = static_cast<u32>(bindings.size());
    info.pBindings = bindings.data();
    if (!flags.empty()) {
        info.pNext = &flags_info;
        if (std::ranges::any_of(flags, [](VkDescriptorBindingFlags f) {
                return (f & VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT) != 0;
            })) {
            info.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
        }
    }

    DescriptorSetLayout layout;
    layout.device_ = device.device();
    if (const VkResult r =
            vkCreateDescriptorSetLayout(layout.device_, &info, nullptr, &layout.layout_);
        r != VK_SUCCESS) {
        return vk_fail("vkCreateDescriptorSetLayout", r);
    }
    device.set_debug_name(layout.layout_, name);
    return layout;
}

DescriptorSetLayout::~DescriptorSetLayout() {
    if (layout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device_, layout_, nullptr);
    }
}

DescriptorSetLayout::DescriptorSetLayout(DescriptorSetLayout&& other) noexcept
    : device_(std::exchange(other.device_, VK_NULL_HANDLE))
    , layout_(std::exchange(other.layout_, VK_NULL_HANDLE)) {}

DescriptorSetLayout& DescriptorSetLayout::operator=(DescriptorSetLayout&& other) noexcept {
    if (this != &other) {
        if (layout_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorSetLayout(device_, layout_, nullptr);
        }
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        layout_ = std::exchange(other.layout_, VK_NULL_HANDLE);
    }
    return *this;
}

// --- DescriptorPool ------------------------------------------------------------------

Result<DescriptorPool> DescriptorPool::create(const Device& device, std::string_view name,
                                              u32 max_sets,
                                              std::span<const VkDescriptorPoolSize> sizes,
                                              VkDescriptorPoolCreateFlags flags) {
    VkDescriptorPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    info.flags = flags;
    info.maxSets = max_sets;
    info.poolSizeCount = static_cast<u32>(sizes.size());
    info.pPoolSizes = sizes.data();

    DescriptorPool pool;
    pool.owner_ = &device;
    if (const VkResult r = vkCreateDescriptorPool(device.device(), &info, nullptr, &pool.pool_);
        r != VK_SUCCESS) {
        return vk_fail("vkCreateDescriptorPool", r);
    }
    device.set_debug_name(pool.pool_, name);
    return pool;
}

DescriptorPool::~DescriptorPool() {
    if (pool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(owner_->device(), pool_, nullptr);
    }
}

DescriptorPool::DescriptorPool(DescriptorPool&& other) noexcept
    : owner_(std::exchange(other.owner_, nullptr))
    , pool_(std::exchange(other.pool_, VK_NULL_HANDLE)) {}

DescriptorPool& DescriptorPool::operator=(DescriptorPool&& other) noexcept {
    if (this != &other) {
        if (pool_ != VK_NULL_HANDLE) {
            vkDestroyDescriptorPool(owner_->device(), pool_, nullptr);
        }
        owner_ = std::exchange(other.owner_, nullptr);
        pool_ = std::exchange(other.pool_, VK_NULL_HANDLE);
    }
    return *this;
}

Result<VkDescriptorSet> DescriptorPool::allocate(const DescriptorSetLayout& layout,
                                                 std::string_view name) {
    return allocate(layout.handle(), name);
}

void DescriptorPool::reset() noexcept {
    if (pool_ != VK_NULL_HANDLE) {
        vkResetDescriptorPool(owner_->device(), pool_, 0);
    }
}

Result<VkDescriptorSet> DescriptorPool::allocate(VkDescriptorSetLayout layout,
                                                 std::string_view name) {
    VkDescriptorSetAllocateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    info.descriptorPool = pool_;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (const VkResult r = vkAllocateDescriptorSets(owner_->device(), &info, &set);
        r != VK_SUCCESS) {
        return vk_fail("vkAllocateDescriptorSets", r);
    }
    owner_->set_debug_name(set, name);
    return set;
}

void write_image(const Device& device, VkDescriptorSet set, u32 binding, VkImageView view,
                 VkSampler sampler, VkImageLayout layout) {
    const VkDescriptorImageInfo image{.sampler = sampler, .imageView = view, .imageLayout = layout};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(device.device(), 1, &write, 0, nullptr);
}

void write_storage_image(const Device& device, VkDescriptorSet set, u32 binding, u32 element,
                         VkImageView view) {
    const VkDescriptorImageInfo image{
        .sampler = VK_NULL_HANDLE, .imageView = view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set;
    write.dstBinding = binding;
    write.dstArrayElement = element;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(device.device(), 1, &write, 0, nullptr);
}

} // namespace plato::rhi
