#include "lit_set.hpp"

#include <array>
#include <span>

namespace plato::render {

Result<LitSet> LitSet::create(const rhi::Device& device, SampledImage shadow_map,
                              SampledImage sky_light) {
    std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
    for (u32 i = 0; i < bindings.size(); ++i) {
        bindings[i] = {.binding = i,
                       .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                       .descriptorCount = 1,
                       .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                       .pImmutableSamplers = nullptr};
    }
    LitSet lit;
    auto layout = rhi::DescriptorSetLayout::create(device, "Lit set", bindings);
    if (!layout) {
        return std::unexpected(layout.error());
    }
    lit.layout_ = std::move(*layout);
    const VkDescriptorPoolSize size{.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                    .descriptorCount = 2};
    auto pool = rhi::DescriptorPool::create(device, "Lit sets", 1, std::span(&size, 1));
    if (!pool) {
        return std::unexpected(pool.error());
    }
    lit.pool_ = std::move(*pool);
    auto set = lit.pool_.allocate(lit.layout_, "Lit");
    if (!set) {
        return std::unexpected(set.error());
    }
    lit.set_ = *set;
    rhi::write_image(device, lit.set_, 0, shadow_map.view, shadow_map.sampler,
                     VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
    rhi::write_image(device, lit.set_, 1, sky_light.view, sky_light.sampler,
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return lit;
}

} // namespace plato::render
