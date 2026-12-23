// The texture table: every texture there is in one descriptor set, by number ("bindless").
//
// Shaders declare it as set 1 (any set will do, but one table is enough):
//
//   [[vk::binding(0, 1)]] Texture2D<float4> textures[];
//   [[vk::binding(1, 1)]] SamplerState texture_sampler;
//   ... textures[NonUniformResourceIndex(index)].Sample(texture_sampler, uv)
//
// and materials hold numbers. So one draw command can draw things with any textures, nothing
// is bound between draws, and what the GPU chooses to draw needs no help from the CPU
// (ADR 0044). A pipeline whose shader has an array without a size gets this table's
// layout for that set.
//
// Entries nothing uses may be empty or written while the GPU is at work (update after bind,
// partially bound). free() is for once the GPU is done with an entry: put it in the deletion
// queue with the image.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/descriptors.hpp>
#include <plato/rhi/vulkan.hpp>

#include <vector>

namespace plato::rhi {

class TextureTable {
public:
    static constexpr u32 capacity = 4096;

    [[nodiscard]] static Result<TextureTable> create(const Device& device);
    /// The layout of its set, as pipelines get it.
    [[nodiscard]] static Result<DescriptorSetLayout> create_layout(const Device& device);

    /// Puts an image that shaders will find in SHADER_READ_ONLY_OPTIMAL in the table. Its
    /// number, or an error if the table is full.
    [[nodiscard]] Result<u32> add(VkImageView view);
    /// Gives a number back.
    void free(u32 index);

    [[nodiscard]] VkDescriptorSet set() const noexcept { return set_; }
    [[nodiscard]] u32 size() const noexcept { return used_ - static_cast<u32>(free_.size()); }

private:
    const Device* device_ = nullptr;
    Sampler sampler_;
    DescriptorSetLayout layout_;
    DescriptorPool pool_;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    std::vector<u32> free_;
    u32 used_ = 0; ///< numbers ever given out
};

} // namespace plato::rhi
