// DebugPass: draws a FrameView's DebugDraw lines (shaders/debug.slang) onto the
// finished picture, against the scene's depth: depth-tested lines first, then the ones drawn over
// everything. Internal to plato::render.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/render/debug_draw.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/buffer.hpp>

#include <vector>

#include "shader_pipeline.hpp"

namespace plato::render {

/// One line end as the shader reads it.
struct DebugVertex {
    vec3 position; ///< camera-relative
    u32 color = 0;
};
static_assert(sizeof(DebugVertex) == 16);

/// The push constants (80 bytes, checked through reflection).
struct DebugConstants {
    mat4 clip_from_world;
    VkDeviceAddress vertices = 0;
    u32 first = 0;
    f32 brightness = 1.0F; ///< 0: black
};
static_assert(sizeof(DebugConstants) == 80);

/// Appends the lines' ends to `out`, relative to `camera` (subtracted in double).
void make_debug_vertices(std::span<const DebugLine> lines, const dvec3& camera,
                         std::vector<DebugVertex>& out);

class DebugPass {
public:
    [[nodiscard]] static Result<DebugPass> create(const rhi::Device& device, ShaderLibrary& shaders,
                                                  VkFormat color, VkFormat depth);

    /// Inside dynamic rendering with the depth attachment the meshes drew into. Writes
    /// the vertices into `frame_buffer` (grown if needed: the GPU must be done with it).
    /// Returns how many lines were drawn.
    [[nodiscard]] Result<u32> record(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view,
                                     rhi::Buffer& frame_buffer);

    [[nodiscard]] ShaderPipeline& tested() noexcept { return tested_; }
    [[nodiscard]] ShaderPipeline& overlay() noexcept { return overlay_; }

private:
    DebugPass(const rhi::Device& device, ShaderPipeline tested, ShaderPipeline overlay) noexcept
        : device_(&device)
        , tested_(std::move(tested))
        , overlay_(std::move(overlay)) {}

    const rhi::Device* device_;
    ShaderPipeline tested_;             ///< depth-tested, no depth writes
    ShaderPipeline overlay_;            ///< no depth test
    std::vector<DebugVertex> vertices_; ///< reused each frame
};

} // namespace plato::render
