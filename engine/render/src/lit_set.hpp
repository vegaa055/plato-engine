// LitSet: the images that every lit pipeline reads (mesh.slang, terrain.slang), as their
// descriptor set 0: the sun's shadow map and the sky's light. Internal to plato::render.
#pragma once

#include <plato/core/result.hpp>
#include <plato/rhi/descriptors.hpp>

namespace plato::render {

/// An image and how to read it.
struct SampledImage {
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
};

class LitSet {
public:
    /// Both must outlive it.
    [[nodiscard]] static Result<LitSet> create(const rhi::Device& device, SampledImage shadow_map,
                                               SampledImage sky_light);

    [[nodiscard]] VkDescriptorSet handle() const noexcept { return set_; }

private:
    rhi::DescriptorSetLayout layout_;
    rhi::DescriptorPool pool_;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
};

} // namespace plato::render
