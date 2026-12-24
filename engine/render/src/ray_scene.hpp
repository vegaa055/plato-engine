// RayScene: what rays go through (ADR 0045), on GPUs that trace them. Internal to plato::render.
//
// Each mesh that is drawn while rays are asked for gets an acceleration structure of its
// triangles in full detail, kept until the mesh goes; one that joints move gets a new one from
// its moved vertices every frame. Octrees share one of a single box, in which the shader goes on
// by itself. Every frame, all instances are put into one structure of those, relative to the
// camera like all that shaders see; what is outside of the view is in it too, as it may cast a
// shadow into it or be mirrored.
//
// Shaders reach it, and what they need to know of what they hit, through GpuRays, whose address
// is in the GpuFrame (lib/frame.slang; lib/rays.slang traces).
#pragma once

#include <plato/core/result.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/acceleration_structure.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/buffer_heap.hpp>

#include <unordered_map>
#include <vector>

#include "mesh_pass.hpp"
#include "render_graph.hpp"

namespace plato::render {

class OctreePass;

/// Mirrors RayInstance in frame.slang.
struct GpuRayInstance {
    VkDeviceAddress instance = 0; ///< GpuInstance
    VkDeviceAddress vertices = 0;
    VkDeviceAddress indices = 0; ///< 0: it is an octree
    VkDeviceAddress nodes = 0;
    u32 levels = 0;
    f32 voxels_per_metre = 0.0F;
    uvec2 reserved{0};
};
static_assert(sizeof(GpuRayInstance) == 48);

/// Mirrors GpuRays in frame.slang.
struct GpuRays {
    static constexpr u32 shadows = 1;
    static constexpr u32 reflections = 2;
    static constexpr u32 sun_blocked = 4;

    VkDeviceAddress scene = 0;
    VkDeviceAddress instances = 0;
    VkDeviceAddress materials = 0;
    u32 flags = 0;
    u32 reserved = 0;
    vec4 shadow{0.0F};
    vec4 reflection{0.0F};
};
static_assert(sizeof(GpuRays) == 64);

/// How `view` has its rays traced: a GpuRays without its addresses. Pure.
[[nodiscard]] GpuRays make_rays(const FrameView& view, u32 height) noexcept;

/// The most rays for a pixel, of each kind.
inline constexpr u32 most_ray_samples = 64;

class RayScene {
public:
    /// Only for a device that has ray_query().
    explicit RayScene(const rhi::Device& device);

    /// Before anything that needs the address of the frame's GpuRays, which it returns.
    /// `frame_buffer`: the slot's, which the GPU must be done with.
    [[nodiscard]] Result<VkDeviceAddress> begin(const FrameView& view, VkExtent2D extent,
                                                rhi::Buffer& frame_buffer,
                                                rhi::DeletionQueue& deletions, u64 in_use_until);
    /// What MeshPass::prepare listed.
    [[nodiscard]] Result<> add(const FrameView& view, const MeshPass& pass,
                               const MeshStore& meshes);
    /// What OctreePass::prepare did.
    [[nodiscard]] Result<> add(const OctreePass& pass);
    /// The pass that builds what is missing, and the frame's own. `skins`: already in the graph,
    /// null if there are none. If it fails, or is not called, no rays are traced this frame.
    [[nodiscard]] Result<> add_to(RenderGraph& graph, const SkinPass* skins);
    /// Tells the graph that `pass` draws with rays.
    void read_by(RenderPass& pass) const { pass.uses(graph_, Use::FragmentTraced); }

    /// A mesh is gone: its structure goes once the GPU is past `safe_after`.
    void forget(MeshHandle mesh, rhi::DeletionQueue& deletions, u64 safe_after);
    /// Everything, once the GPU is past `safe_after`: for when no rays are wanted any more.
    void release(rhi::DeletionQueue& deletions, u64 safe_after);

    [[nodiscard]] u32 instances() const noexcept { return count_; }
    [[nodiscard]] usize structures() const noexcept { return meshes_.size(); }
    [[nodiscard]] u32 builds() const noexcept { return static_cast<u32>(builds_.size()); }
    /// GPU memory of all structures, without the scratch memory.
    [[nodiscard]] u64 bytes() const noexcept { return heap_.used_bytes(); }

private:
    struct Structure {
        rhi::BufferRange range;
        rhi::AccelerationStructure structure;
    };
    [[nodiscard]] Result<Structure> make(std::string_view name, const rhi::AccelerationInput& input,
                                         u64 size);
    void retire(Structure&& old, rhi::DeletionQueue& deletions, u64 safe_after);
    /// Notes that `into` is to be built this frame.
    void build(const rhi::AccelerationInput& input, u64 scratch, const Structure& into);
    /// The next instance: `rows`, camera-relative, its structure and what shaders need to know.
    void put(const std::array<vec4, 3>& rows, const Structure& structure, bool casts,
             const GpuRayInstance& what);
    /// The one of the mesh, built if it is new.
    [[nodiscard]] Result<const Structure*> of_mesh(MeshHandle handle, const GpuMesh& mesh);
    /// The one for the next of the meshes that joints have moved to `vertices`.
    [[nodiscard]] Result<const Structure*> of_moved(const GpuMesh& mesh, VkDeviceAddress vertices);

    const rhi::Device* device_;
    rhi::BufferHeap heap_; ///< all structures
    AccessState state_;    ///< of that
    GraphBuffer graph_;
    std::unordered_map<MeshHandle, Structure> meshes_;
    std::vector<Structure> moved_; ///< reused from frame to frame, larger where need be
    Structure box_;
    rhi::Buffer box_data_;
    Structure all_;
    u32 all_room_ = 0; ///< how many instances that has room for
    rhi::Buffer scratch_;

    // The frame's.
    struct Build {
        rhi::AccelerationInput input;
        VkAccelerationStructureKHR target = VK_NULL_HANDLE;
        u64 scratch = 0;
        u32 round = 0;  ///< those of a round are built at once
        u64 offset = 0; ///< into the scratch memory
    };
    std::vector<Build> builds_;
    std::byte* bytes_ = nullptr;
    VkDeviceAddress address_ = 0;
    u64 instances_at_ = 0;
    u64 list_at_ = 0;
    u32 room_ = 0;
    u32 count_ = 0;
    u32 moving_ = 0;
    GpuRays rays_;
    rhi::DeletionQueue* deletions_ = nullptr;
    u64 in_use_until_ = 0;
};

} // namespace plato::render
