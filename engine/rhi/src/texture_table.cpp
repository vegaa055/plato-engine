#include <plato/core/assert.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/texture_table.hpp>

#include <algorithm>
#include <array>

namespace plato::rhi {

Result<DescriptorSetLayout> TextureTable::create_layout(const Device& device) {
    // Every stage, whichever a shader uses it in: then all pipelines' layouts for it are alike,
    // and one set fits them all.
    const std::array<VkDescriptorSetLayoutBinding, 2> bindings = {{
        {.binding = 0,
         .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
         .descriptorCount = capacity,
         .stageFlags = VK_SHADER_STAGE_ALL,
         .pImmutableSamplers = nullptr},
        {.binding = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER,
         .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_ALL,
         .pImmutableSamplers = nullptr},
    }};
    const std::array<VkDescriptorBindingFlags, 2> flags = {
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
            VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT,
        0};
    return DescriptorSetLayout::create(device, "Texture table", bindings, flags);
}

Result<TextureTable> TextureTable::create(const Device& device) {
    TextureTable table;
    table.device_ = &device;
    auto sampler = Sampler::create(device, {.name = "Textures",
                                            .address = VK_SAMPLER_ADDRESS_MODE_REPEAT,
                                            .mips = true,
                                            .anisotropy = 8.0F});
    if (!sampler) {
        return std::unexpected(sampler.error());
    }
    table.sampler_ = std::move(*sampler);
    auto layout = create_layout(device);
    if (!layout) {
        return std::unexpected(layout.error());
    }
    table.layout_ = std::move(*layout);
    const std::array<VkDescriptorPoolSize, 2> sizes = {
        {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, capacity}, {VK_DESCRIPTOR_TYPE_SAMPLER, 1}}};
    auto pool = DescriptorPool::create(device, "Texture table", 1, sizes,
                                       VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT);
    if (!pool) {
        return std::unexpected(pool.error());
    }
    table.pool_ = std::move(*pool);
    const auto set = table.pool_.allocate(table.layout_, "Texture table");
    if (!set) {
        return std::unexpected(set.error());
    }
    table.set_ = *set;

    const VkDescriptorImageInfo info{.sampler = table.sampler_.handle(),
                                     .imageView = VK_NULL_HANDLE,
                                     .imageLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = table.set_;
    write.dstBinding = 1;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    write.pImageInfo = &info;
    vkUpdateDescriptorSets(device.device(), 1, &write, 0, nullptr);
    return table;
}

Result<u32> TextureTable::add(VkImageView view) {
    u32 index = used_;
    if (!free_.empty()) {
        index = free_.back();
        free_.pop_back();
    } else if (used_ == capacity) {
        return fail(ErrorCode::OutOfMemory, "more than {} textures at once", capacity);
    } else {
        ++used_;
    }
    const VkDescriptorImageInfo info{.sampler = VK_NULL_HANDLE,
                                     .imageView = view,
                                     .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set_;
    write.dstBinding = 0;
    write.dstArrayElement = index;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    write.pImageInfo = &info;
    vkUpdateDescriptorSets(device_->device(), 1, &write, 0, nullptr);
    return index;
}

void TextureTable::free(u32 index) {
    PLATO_ASSERT(index < used_ && std::ranges::find(free_, index) == free_.end());
    free_.push_back(index);
}

} // namespace plato::rhi
