// What a render graph works out before anything is recorded (ADR 0040). Internal to
// plato::render.
//
// Pure: it takes what each pass says it does to which images and buffers, and returns which
// passes run, the barriers before each, and how long each transient image is needed. No
// Vulkan call is made here, so all of it is tested without a GPU. RenderGraph
// (render_graph.hpp) collects the passes and carries the plan out.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/vulkan.hpp>

#include <span>
#include <string_view>
#include <vector>

namespace plato::render {

/// What a pass does with an image or a buffer.
enum class Use : u8 {
    // Images. The attachments' graphics pipelines may also blend with, or test against, what
    // is there.
    ColorAttachment,
    DepthAttachment,
    DepthTested,     ///< depth tests against it, and does not write it
    FragmentSampled, ///< a texture for fragment shaders
    ComputeSampled,  ///< a texture for compute shaders
    ComputeImage,    ///< a compute shader reads and writes its texels
    Presented,       ///< the swapchain shows it (only as an image's last use)
    // Either.
    CopySource,
    CopyTarget,
    // Buffers.
    VertexRead,   ///< vertex and index data, or read by a vertex shader
    FragmentRead, ///< read by a fragment shader
    ComputeRead,
    ComputeWrite,   ///< read and written by a compute shader
    IndirectRead,   ///< the draws or dispatches in it are run
    BuildRead,      ///< acceleration structures are built from it
    BuildWrite,     ///< acceleration structures are built in it, some from others in it
    FragmentTraced, ///< fragment shaders trace rays through the structures in it
    HostRead,       ///< the CPU reads it once the submission is done (only as a last use)
};

/// A use in Vulkan's words.
struct Access {
    VkPipelineStageFlags2 stages = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 access = VK_ACCESS_2_NONE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED; ///< images only
    bool writes = false;
    bool operator==(const Access&) const = default;
};
[[nodiscard]] Access access_of(Use use, VkImageAspectFlags aspect) noexcept;
/// What an image must have been created with for `use`.
[[nodiscard]] VkImageUsageFlags image_usage_of(Use use) noexcept;
[[nodiscard]] std::string_view to_string(Use use) noexcept;

/// What the GPU has done to a resource up to some point in its queue: what the next use of
/// it may have to wait for. An imported resource's outlives the frame.
struct AccessState {
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    /// The last write, or change of layout (which is one, with no access of its own).
    VkPipelineStageFlags2 write_stages = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 write_access = VK_ACCESS_2_NONE;
    /// The reads since: any of these stages sees that write by any of these accesses.
    VkPipelineStageFlags2 read_stages = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 read_access = VK_ACCESS_2_NONE;
    bool operator==(const AccessState&) const = default;
};

/// What a pass needs of what is in a resource before it.
enum class Before : u8 {
    Keep,    ///< it builds on it, or reads it
    Discard, ///< it replaces all of it (clears it, or draws every pixel)
};

struct PlannedUse {
    u32 resource = 0;
    Use use = Use::FragmentSampled;
    Before before = Before::Keep;
};

struct PassInfo {
    std::string_view name;
    std::vector<PlannedUse> uses;
    /// Runs even if nothing uses what it writes.
    bool keep = false;
};

struct ResourceInfo {
    std::string_view name;
    bool image = true;
    /// Made for the frame, with nothing in it, and gone after its last use.
    bool transient = false;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
};

/// The passes that run: a pass is dropped if it is not kept, and writes only transient images
/// that no pass that runs goes on to use. Fails, naming the pass, for a use that makes no
/// sense: a transient image read before anything is in it, a resource written and used in
/// another way at once, a buffer used as only an image can be.
[[nodiscard]] Result<std::vector<bool>> passes_to_run(std::span<const PassInfo> passes,
                                                      std::span<const ResourceInfo> resources);

/// The first and last pass that uses a resource, of those that run.
struct Lifetime {
    static constexpr u32 none = ~0U;
    u32 first = none;
    u32 last = 0;
    [[nodiscard]] bool used() const noexcept { return first != none; }
    [[nodiscard]] bool overlaps(const Lifetime& other) const noexcept {
        return used() && other.used() && first <= other.last && other.first <= last;
    }
};
[[nodiscard]] std::vector<Lifetime> lifetimes(std::span<const PassInfo> passes,
                                              const std::vector<bool>& runs, usize resources);

/// A transient image's need for memory.
struct MemoryNeed {
    u64 size = 0;
    u64 alignment = 1;
    u32 type_bits = ~0U; ///< the memory types it can be in
    Lifetime life;
};
struct MemoryBlock {
    u64 size = 0;
    u64 alignment = 1;
    u32 type_bits = ~0U;
};
/// Images whose lifetimes do not overlap take turns in the same block.
struct MemoryPlan {
    std::vector<MemoryBlock> blocks;
    std::vector<u32> block_of; ///< for each need
};
[[nodiscard]] MemoryPlan share_memory(std::span<const MemoryNeed> needs);

struct ImageBarrier {
    u32 resource = 0;
    VkPipelineStageFlags2 from_stages = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 from_access = VK_ACCESS_2_NONE;
    VkPipelineStageFlags2 to_stages = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 to_access = VK_ACCESS_2_NONE;
    VkImageLayout from_layout = VK_IMAGE_LAYOUT_UNDEFINED; ///< UNDEFINED: discard it
    VkImageLayout to_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    bool operator==(const ImageBarrier&) const = default;
};
/// All of a pass's waits, to record at once before it.
struct Barriers {
    std::vector<ImageBarrier> images;
    /// For buffers, and for memory that images take turns in: one for all of them.
    VkPipelineStageFlags2 from_stages = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 from_access = VK_ACCESS_2_NONE;
    VkPipelineStageFlags2 to_stages = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 to_access = VK_ACCESS_2_NONE;
    [[nodiscard]] bool memory() const noexcept { return from_stages != VK_PIPELINE_STAGE_2_NONE; }
    [[nodiscard]] bool empty() const noexcept { return images.empty() && !memory(); }
};

/// A block of memory that transient images are in.
struct BlockUse {
    AccessState state;   ///< of the image in it last, in this frame or an earlier one
    bool shared = false; ///< more than one image takes turns in it
};

/// The barriers before each pass that runs. A read is waited for once, for every read up to
/// the next write. `states` has each resource's state before the first pass (a transient
/// image's is not looked at) and is left with those after the last. `block_of` gives each
/// resource's block (looked at for transient ones only); `blocks` is left as the frame leaves
/// it.
[[nodiscard]] std::vector<Barriers>
plan_barriers(std::span<const PassInfo> passes, const std::vector<bool>& runs,
              std::span<const ResourceInfo> resources, std::span<AccessState> states,
              std::span<const u32> block_of, std::span<BlockUse> blocks);

} // namespace plato::render
