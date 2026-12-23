// Beginning dynamic rendering, shared by the render graph and the passes that draw into an
// image's layers themselves; and the barrier between a pass's own dispatches. Internal to
// plato::render.
#pragma once

#include <plato/core/types.hpp>
#include <plato/rhi/vulkan.hpp>

#include <span>

namespace plato::render {

/// Begin rendering into attachments of `extent`, with the viewport and scissor covering it.
inline void begin_rendering(VkCommandBuffer cmd, VkExtent2D extent,
                            std::span<const VkRenderingAttachmentInfo> colors,
                            const VkRenderingAttachmentInfo* depth) {
    VkRenderingInfo rendering{};
    rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rendering.renderArea = {.offset = {0, 0}, .extent = extent};
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = static_cast<u32>(colors.size());
    rendering.pColorAttachments = colors.data();
    rendering.pDepthAttachment = depth;
    vkCmdBeginRendering(cmd, &rendering);

    const VkViewport viewport{.x = 0.0F,
                              .y = 0.0F,
                              .width = static_cast<f32>(extent.width),
                              .height = static_cast<f32>(extent.height),
                              .minDepth = 0.0F,
                              .maxDepth = 1.0F};
    const VkRect2D scissor{.offset = {0, 0}, .extent = extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
}

/// The same into one colour or depth view, which the caller's pass declared as such an
/// attachment. `color` or `depth` may be VK_NULL_HANDLE (not both). Depth clears to 0, the
/// far side (reverse-Z).
inline void begin_rendering(VkCommandBuffer cmd, VkExtent2D extent, VkImageView color,
                            VkImageView depth, VkAttachmentLoadOp load) {
    VkRenderingAttachmentInfo attachment{};
    attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    attachment.loadOp = load;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfo colors = attachment;
    colors.imageView = color;
    colors.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.imageView = depth;
    attachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    begin_rendering(cmd, extent,
                    std::span<const VkRenderingAttachmentInfo>(
                        &colors, color != VK_NULL_HANDLE ? usize{1} : usize{0}),
                    depth != VK_NULL_HANDLE ? &attachment : nullptr);
}

/// Between two dispatches of one pass, where the second reads what the first wrote. (Between
/// passes the graph sees to it.)
inline void compute_after_compute(VkCommandBuffer cmd) {
    VkMemoryBarrier2 written{};
    written.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    written.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    written.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    written.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    written.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &written;
    vkCmdPipelineBarrier2(cmd, &dependency);
}

} // namespace plato::render
