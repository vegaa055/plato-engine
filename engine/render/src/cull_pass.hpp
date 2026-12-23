// CullPass: the GPU chooses which meshlets are drawn (cull.slang, ADR 0042). Internal to
// plato::render.
//
// MeshPass::prepare lists what there is to draw (CullInput): for the camera the opaque and the
// blended, for the sun the casters. Here compute shaders ask about every meshlet of a list, once
// for each view that looks at the list, and write indirect draws of those it sees, and how
// many. A frame goes:
//
//   Culling         the cascades' casters; the opaque that the last frame's depths do not hide
//   (Shadows)       draws cascade(c)
//   (Scene)         draws first()
//   Depth pyramid   from the depths of that
//   Culling         the opaque put aside before, and the blended, by this frame's depths
//   (Scene, rest)   draws again() and blended()
//
// Without occlusion culling there is only the first of the three: MeshPass then draws
// first() and blended() at once.
#pragma once

#include <plato/core/result.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/buffer.hpp>

#include <array>
#include <span>

#include "depth_pyramid.hpp"
#include "render_graph.hpp"
#include "shader_pipeline.hpp"
#include "shadow_cascades.hpp"
#include "skin_pass.hpp"

namespace plato::render {

/// Mirrors CullView in cull.slang.
struct GpuCullView {
    std::array<vec4, 6> planes{}; ///< inside: dot(xyz, p) + w >= 0; unit normals
    vec4 eye_x{0.0F};             ///< the pyramid's view: rows, and what to add in its axes
    vec4 eye_y{0.0F};
    vec4 eye_z{0.0F};
    vec4 lens{0.0F}; ///< the projection's scales, the nearest distance drawn
    uvec2 size{1};   ///< the pyramid's picture, pixels
    u32 flags = 0;
    u32 reserved = 0;
    u32 reserved2[4] = {};
};
static_assert(sizeof(GpuCullView) == 192);
inline constexpr u32 cull_hidden = 1;
inline constexpr u32 cull_facing = 2;

/// Mirrors Run in cull.slang: an instance's meshlets (or some, where a batch is
/// full), in slots that follow each other.
struct GpuMeshletRun {
    static constexpr u32 both_sides = 1U << 31U;
    u32 instance = 0;
    u32 first_slot = 0;
    u32 count = 0; ///< `both_sides` with it: may be seen from behind
    u32 first_meshlet = 0;
};
static_assert(sizeof(GpuMeshletRun) == 16);

/// Mirrors Group in cull.slang: 64 slots, a workgroup's work.
struct GpuCullGroup {
    static constexpr u32 slots = 64;
    u32 first_run = 0;
    u32 batch = 0;
};
static_assert(sizeof(GpuCullGroup) == 8);

/// Mirrors Batch in cull.slang: what one command draws.
struct GpuCullBatch {
    /// Every device draws at least 65535 meshlets in one command.
    static constexpr u32 most_groups = 65535 / GpuCullGroup::slots;
    u32 first_group = 0;
    u32 groups = 0;
};
static_assert(sizeof(GpuCullBatch) == 8);

/// Mirrors Counts in cull.slang.
struct GpuCullCounts {
    u32 outside = 0;
    u32 facing_away = 0;
    u32 hidden = 0;
    u32 drawn = 0;
    u32 triangles = 0;
    u32 reserved[3] = {};
};
static_assert(sizeof(GpuCullCounts) == 32);

/// The push constants of cull.slang (112 bytes, checked through reflection).
struct CullConstants {
    VkDeviceAddress view = 0;
    VkDeviceAddress instances = 0;
    VkDeviceAddress meshes = 0;
    VkDeviceAddress runs = 0;
    VkDeviceAddress groups = 0;
    VkDeviceAddress batches = 0;
    VkDeviceAddress seen = 0;
    VkDeviceAddress aside = 0;
    VkDeviceAddress before = 0;
    VkDeviceAddress draws = 0;
    VkDeviceAddress drawn = 0;
    VkDeviceAddress counts = 0;
    u32 group_count = 0;
    u32 run_count = 0;
    u32 row = 0;
    u32 step = 0;
};
static_assert(sizeof(CullConstants) == 112);

/// The frame's views: the camera's twice (by the last frame's depths, then by this one's),
/// then the cascades'.
struct CullViews {
    static constexpr u32 first = 0;
    static constexpr u32 again = 1;
    static constexpr u32 cascades = 2;
    std::array<GpuCullView, cascades + max_cascades> views{};
};

/// Where the camera was when the depths were drawn that the pyramid has.
struct PyramidView {
    dvec3 position{0.0};
    mat3 rotation{1.0F}; ///< the camera's axes from the world's
    vec3 lens{1.0F, -1.0F, 0.0F};
};

/// The sides of what `clip_from_world` (camera-relative, reverse-Z) shows of the world: the
/// four round it and the nearest, and with `both_ends` (a cascade's) the farthest.
[[nodiscard]] std::array<vec4, 6> view_planes(const mat4& clip_from_world, bool both_ends) noexcept;
/// Has `view` ask by a pyramid seen from `seen`, of things relative to a camera at `position`.
void ask_pyramid(GpuCullView& view, const PyramidView& seen, const dvec3& position,
                 VkExtent2D picture) noexcept;
[[nodiscard]] PyramidView pyramid_view(const Camera& camera, f32 aspect) noexcept;

/// Meshlets to ask about.
struct CullList {
    VkDeviceAddress runs = 0;    ///< GpuMeshletRun
    VkDeviceAddress groups = 0;  ///< GpuCullGroup
    VkDeviceAddress batches = 0; ///< GpuCullBatch
    u32 run_count = 0;
    u32 group_count = 0;
    u32 batch_count = 0;
};

/// What MeshPass::prepare put in the frame's buffer.
struct CullInput {
    VkDeviceAddress views = 0; ///< CullViews
    VkDeviceAddress instances = 0;
    VkDeviceAddress meshes = 0;
    CullList opaque;
    CullList blended;
    CullList casters;
};

/// Draws that the GPU wrote for a list: those of a batch begin at its first group's first slot,
/// and there are as many as its number (a u32) says.
struct IndirectDraws {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize draws = 0;   ///< where the first slot's is, VkDrawIndexedIndirectCommand
    VkDeviceSize numbers = 0; ///< where the first batch's is
};
/// The same with what the shaders need to write them.
struct CullTarget {
    IndirectDraws written;
    VkDeviceSize seen = 0;
    VkDeviceSize before = 0;
};

/// A frame's counts on their way back; one for each frame in flight.
struct CullReadback {
    rhi::Buffer buffer;
    bool pending = false;
    AccessState state;
};

class CullPass {
public:
    [[nodiscard]] static Result<CullPass> create(const rhi::Device& device, ShaderLibrary& shaders);

    /// Before MeshPass::prepare: the frame's views, for it to put in its buffer.
    [[nodiscard]] Result<CullViews> begin(const FrameView& view, VkExtent2D extent,
                                          const CascadeSet& cascades, rhi::DeletionQueue& deletions,
                                          u64 in_use_until);

    /// The first pass, before anything is drawn. `cascades`: how many look at the casters.
    /// `skins`: what moves some of the meshes, already in the graph; null if nothing does.
    /// What is given must last until the graph has executed.
    [[nodiscard]] Result<> add_first(RenderGraph& graph, const CullInput& input, u32 cascades,
                                     rhi::DeletionQueue& deletions, u64 in_use_until,
                                     const SkinPass* skins = nullptr);
    /// Whether there is a second one: whether what may be hidden is culled this frame.
    [[nodiscard]] bool twice() const noexcept { return twice_; }
    /// The pyramid and the second pass, once `depth` has the terrain and first().
    void add_again(RenderGraph& graph, GraphImage depth);
    /// Copies the counts out, after all.
    void add_readback(RenderGraph& graph, CullReadback& readback);
    /// Once the GPU has finished the frame.
    void read(CullReadback& readback, RendererStats& stats) const;

    /// The indirect draws in the graph, for passes that draw them (Use::IndirectRead).
    [[nodiscard]] GraphBuffer draws() const noexcept { return draws_graph_; }
    [[nodiscard]] const IndirectDraws& first() const noexcept { return first_.written; }
    [[nodiscard]] const IndirectDraws& again() const noexcept { return again_.written; }
    [[nodiscard]] const IndirectDraws& blended() const noexcept { return blended_.written; }
    [[nodiscard]] const IndirectDraws& cascade(u32 index) const noexcept {
        return cascades_[index].written;
    }

    /// For hot reload.
    [[nodiscard]] std::array<ComputeShader*, 4> shaders() noexcept {
        return {&cull_, &sum_, &write_, &pyramid_.reduce()};
    }

private:
    /// Which GpuCullCounts each dispatch adds to: the views', and the blended's own.
    static constexpr u32 blended_counts = CullViews::cascades + max_cascades;
    static constexpr u64 counts_size = (blended_counts + 1) * sizeof(GpuCullCounts);

    CullPass(const rhi::Device& device, ComputeShader cull, ComputeShader sum, ComputeShader write,
             DepthPyramid pyramid) noexcept
        : device_(&device)
        , cull_(std::move(cull))
        , sum_(std::move(sum))
        , write_(std::move(write))
        , pyramid_(std::move(pyramid)) {}

    /// A list as a view sees it, and where that goes.
    struct Task {
        const CullList* list = nullptr;
        const CullTarget* target = nullptr;
        u32 view = 0;
        u32 counts = 0;
        u32 step = 0;
    };
    void run(VkCommandBuffer cmd, std::span<const Task> tasks) const;

    const rhi::Device* device_;
    ComputeShader cull_;
    ComputeShader sum_;
    ComputeShader write_;
    DepthPyramid pyramid_;
    PyramidView seen_from_; ///< what the pyramid was, or in this frame will be, seen from
    rhi::Buffer draws_;     ///< shared by the frames in flight, as they run in order
    rhi::Buffer counts_;
    rhi::Buffer zeros_;
    AccessState draws_state_;
    AccessState counts_state_;
    // This frame's.
    CullInput input_;
    CullTarget first_;
    CullTarget again_;
    CullTarget blended_;
    std::array<CullTarget, max_cascades> cascades_{};
    VkDeviceSize aside_ = 0; ///< what is put aside of the opaque
    bool twice_ = false;
    const SkinPass* skins_ = nullptr;
    GraphBuffer draws_graph_;
    GraphBuffer counts_graph_;
    GraphImage pyramid_graph_;
};

} // namespace plato::render
