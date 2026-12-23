// RenderGraph: a frame as passes that say what they use (ADR 0040). Internal to
// plato::render.
//
//   graph.begin();
//   const GraphImage target = graph.import_image({...the swapchain's image...}, state);
//   const GraphImage depth = graph.create_image({.name = "Depth", .extent = extent,
//                                                .format = VK_FORMAT_D32_SFLOAT});
//   graph.add_pass("Scene")
//       .color(target, vec4(0, 0, 0, 1))              // cleared to this
//       .depth(depth, 0.0F)
//       .uses(shadow_map, Use::FragmentSampled)
//       .record([&](const PassContext& pass) { ...draws into pass.cmd... });
//   graph.add_pass("Overlay").color(target).record(...); // over what is there
//   graph.finish(target, Use::Presented);
//   graph.execute(cmd, &profiler, deletions, timeline.last_submitted());
//
// From that the graph works out everything between the passes (graph_plan.hpp):
//
//   - The barriers and changes of layout, all those before a pass at once. No pass has any
//     of its own for what it declared.
//   - Which passes run: one that only makes transient images nobody uses is dropped.
//   - The transient images (create_image): they hold nothing before their first pass or after
//     their last, exist only while the graph does, and take turns in the same memory where
//     their passes allow. They are kept from frame to frame, and made anew only when what is
//     asked for no longer fits them.
//   - Loading and storing attachments: a transient image is not stored for nobody.
//
// Passes run in the order they were added: put what must come first first. A pass with
// attachments runs inside rendering, with the viewport and scissor covering them; one without
// can begin rendering itself (begin_rendering: into an image's layers), for attachments it
// declared with uses().
//
// An image or buffer that outlives the frame is imported, with the AccessState its owner
// keeps for it: what the GPU last did to it, which the graph reads and brings up to date.
// Everything is tracked whole: not by layer, nor by part of a buffer.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/descriptors.hpp>
#include <plato/rhi/gpu_profiler.hpp>
#include <plato/rhi/pipeline.hpp>

#include <deque>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "graph_plan.hpp"

namespace plato::rhi {
class DeletionQueue;
class Device;
} // namespace plato::rhi

namespace plato::render {

class RenderGraph;

/// An image or a buffer in this frame's graph.
struct GraphImage {
    u32 index = ~0U;
};
struct GraphBuffer {
    u32 index = ~0U;
};

/// What a pass records with.
struct PassContext {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkExtent2D extent{}; ///< its attachments' (zero without any)
    const RenderGraph* graph = nullptr;
    const rhi::Device* device = nullptr;
    rhi::GpuProfiler* profiler = nullptr;
    rhi::DescriptorPool* sets = nullptr;

    /// Labels and times part of the pass, for a scope (the pass itself should be untimed()).
    [[nodiscard]] rhi::GpuScope part(std::string_view name) const {
        return {*device, profiler, cmd, name};
    }
    /// Binds images that the pass uses as FragmentSampled to `pipeline` as its set 0, from
    /// binding 0 on, all through `sampler`. False (logged) if there are no more sets: do not
    /// draw then.
    [[nodiscard]] bool bind_images(const rhi::GraphicsPipeline& pipeline,
                                   std::span<const GraphImage> images, VkSampler sampler) const;
};

class RenderPass {
public:
    using Record = std::move_only_function<void(const PassContext&)>;

    /// Draw into `image`, cleared first, or over what is there.
    RenderPass& color(GraphImage image, const vec4& clear);
    RenderPass& color(GraphImage image);
    /// Draw every pixel of `image`: what is there is not loaded.
    RenderPass& covers(GraphImage image);
    RenderPass& depth(GraphImage image, f32 clear);
    RenderPass& depth(GraphImage image);
    /// Any other use. `before`: Discard if the pass writes all of it.
    RenderPass& uses(GraphImage image, Use use, Before before = Before::Keep);
    RenderPass& uses(GraphBuffer buffer, Use use, Before before = Before::Keep);
    /// It runs even if nothing uses what it makes.
    RenderPass& keep();
    /// Labelled only: its parts are timed instead.
    RenderPass& untimed();
    /// What it does. It must not outlive what it captures: it runs in execute().
    RenderPass& record(Record record);

private:
    friend class RenderGraph;
    struct Attachment {
        u32 image = ~0U;
        std::optional<vec4> clear;
        bool load = true; ///< if not cleared
    };
    PassInfo info_;
    std::vector<Attachment> colors_;
    Attachment depth_; ///< x of its clear
    bool timed_ = true;
    Record record_;
};

struct GraphStats {
    u32 passes = 0;           ///< that ran
    u32 dropped = 0;          ///< that did not
    u32 barriers = 0;         ///< images and memory, in however many commands
    u32 transient_images = 0; ///< kept
    u64 transient_bytes = 0;  ///< of memory for them
    u64 unshared_bytes = 0;   ///< what they would take without sharing
    u32 rebuilds = 0;         ///< times the transient images were made, so far
};

class RenderGraph {
public:
    explicit RenderGraph(const rhi::Device& device) noexcept
        : device_(&device) {}

    /// A new frame: forgets the last one's passes and handles, not the transient images.
    void begin();

    struct ImportedImage {
        std::string_view name; ///< names must last until execute() returns
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE; ///< to draw into it as an attachment
        VkExtent2D extent{};
        VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    };
    [[nodiscard]] GraphImage import_image(const ImportedImage& image, AccessState& state);
    [[nodiscard]] GraphImage import_image(std::string_view name, const rhi::Image& image,
                                          AccessState& state);
    [[nodiscard]] GraphBuffer import_buffer(std::string_view name, AccessState& state);

    struct TransientImage {
        std::string_view name;
        VkExtent2D extent{};
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    };
    [[nodiscard]] GraphImage create_image(const TransientImage& image);

    /// The next pass. The reference is good until the next begin().
    RenderPass& add_pass(std::string_view name);
    /// What something is used for after every pass, outside the graph.
    void finish(GraphImage image, Use use);
    void finish(GraphBuffer buffer, Use use);

    /// Records the frame. Passes take the descriptor sets of their images from `sets`, which
    /// the GPU must be done with (null: none may). Transient images that no longer fit are
    /// retired after `in_use_until`. On failure nothing was recorded, and it says which pass is
    /// wrong.
    [[nodiscard]] Result<> execute(VkCommandBuffer cmd, rhi::GpuProfiler* profiler,
                                   rhi::DeletionQueue& deletions, u64 in_use_until,
                                   rhi::DescriptorPool* sets = nullptr);

    /// While executing: what an image of the graph is.
    [[nodiscard]] VkImage image(GraphImage image) const { return resources_[image.index].image; }
    [[nodiscard]] VkImageView view(GraphImage image) const { return resources_[image.index].view; }

    [[nodiscard]] const GraphStats& stats() const noexcept { return stats_; }

private:
    struct Resource {
        ResourceInfo info;
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkExtent2D extent{};
        VkFormat format = VK_FORMAT_UNDEFINED;
        AccessState* state = nullptr; ///< imported: its owner's
    };
    /// A transient image kept from frame to frame.
    struct Kept {
        std::string name;
        VkExtent2D extent{};
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkImageUsageFlags usage = 0;
        u32 block = 0;
        rhi::Image image;
    };
    struct TransientImages {
        // The memory goes last.
        std::vector<rhi::ImageMemory> memory;
        std::vector<Kept> images;
    };

    [[nodiscard]] Result<> check_attachments(std::span<const PassInfo> passes) const;
    /// Gives each transient image that is used one of the kept ones, in `block_of` too;
    /// false if they do not all fit.
    [[nodiscard]] bool fit(std::span<const Lifetime> lives,
                           std::span<const VkImageUsageFlags> usages, std::vector<u32>& block_of);
    [[nodiscard]] Result<> make_images(std::span<const Lifetime> lives,
                                       std::span<const VkImageUsageFlags> usages);
    void record_barriers(VkCommandBuffer cmd, const Barriers& barriers);
    void begin_attachments(VkCommandBuffer cmd, const RenderPass& pass, VkExtent2D extent,
                           u32 index, std::span<const Lifetime> lives) const;

    const rhi::Device* device_;
    std::vector<Resource> resources_;
    std::deque<RenderPass> passes_;
    PassInfo last_uses_;
    TransientImages kept_;
    std::vector<BlockUse> blocks_;
    GraphStats stats_;
};

} // namespace plato::render
