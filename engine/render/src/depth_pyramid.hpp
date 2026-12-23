// DepthPyramid: the farthest depth in ever larger squares of the picture, so that whether
// something is hidden can be asked with four reads (depth_pyramid.slang makes it, cull.slang
// asks). Internal to plato::render.
//
// It is kept from frame to frame: the next one's first guess at what is hidden is by it.
#pragma once

#include <plato/core/result.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/descriptors.hpp>

#include "render_graph.hpp"
#include "shader_pipeline.hpp"

namespace plato::render {

/// The push constants of depth_pyramid.slang (24 bytes, checked through reflection).
struct PyramidConstants {
    uvec2 from{0};
    uvec2 to{0};
    u32 mip = 0;
    u32 reserved = 0;
};
static_assert(sizeof(PyramidConstants) == 24);

/// The first mip's size for a picture: half of it, its sides rounded up to powers of two, so
/// that every mip's texels are whole squares of pixels.
[[nodiscard]] VkExtent2D pyramid_size(VkExtent2D picture) noexcept;
/// Down to one texel.
[[nodiscard]] u32 pyramid_mips(VkExtent2D size) noexcept;

class DepthPyramid {
public:
    /// As many as the shader's array has.
    static constexpr u32 max_mips = 16;

    /// `reader`: the set layout by which it is read (binding 0, a combined image sampler). It
    /// must outlive this.
    [[nodiscard]] static Result<DepthPyramid> create(const rhi::Device& device,
                                                     ShaderLibrary& shaders);

    /// Makes it for pictures of this size, unless it is. What was in it is lost then.
    [[nodiscard]] Result<> resize(VkExtent2D picture, VkDescriptorSetLayout reader,
                                  rhi::DeletionQueue& deletions, u64 in_use_until);

    /// This frame's, holding what the last pass that made it left there. After resize().
    [[nodiscard]] GraphImage import(RenderGraph& graph);
    /// The pass that makes it from `depth`.
    void add_to(RenderGraph& graph, GraphImage depth, GraphImage pyramid);

    /// Whether anything is in it, and of a picture of which size.
    [[nodiscard]] bool filled() const noexcept { return filled_; }
    [[nodiscard]] VkExtent2D picture() const noexcept { return picture_; }
    /// To read it by, while it is ComputeSampled.
    [[nodiscard]] VkDescriptorSet reader() const noexcept { return kept_.reader; }

    [[nodiscard]] ComputeShader& reduce() noexcept { return reduce_; }

private:
    DepthPyramid(const rhi::Device& device, ComputeShader reduce) noexcept
        : device_(&device)
        , reduce_(std::move(reduce)) {}

    /// What follows the picture's size.
    struct Kept {
        rhi::Image image;
        rhi::DescriptorPool pool;
        VkDescriptorSet reader = VK_NULL_HANDLE;
        VkDescriptorSet mips = VK_NULL_HANDLE; ///< set 1 of the shader that makes it
    };

    const rhi::Device* device_;
    ComputeShader reduce_;
    rhi::Sampler sampler_;
    Kept kept_;
    AccessState state_;
    VkExtent2D picture_{};
    bool filled_ = false;
};

} // namespace plato::render
