// The sandbox's voxel bodies: a carvable asteroid made of chunks, meshed on worker
// threads and drawn like any model.
//
// An entity with sandbox.Voxels names a plato.VoxelBody asset and a material. Once the
// asset has loaded (in the background), "Voxel generation" (Input, headless too)
// generates the voxels (VoxelBody, never saved) on the job system's threads, and gives
// the entity a plato.VoxelCollider pointing at them: with a plato.RigidBody, they are
// solid (ADR 0029), and every edit below reaches physics. A new version of the asset, or
// another asset named in Voxels (the inspector), generates them again; an asset that
// failed to load is generated once its file is fixed. Each frame "Voxel bodies" then
//   - casts the mouse ray (VoxelCursor) into every body and remembers the voxel hit;
//   - carves a sphere there (left click) or builds one on the face hit (middle click or
//     G), of the type that was hit;
//   - hands every chunk an edit touched to the meshing queue, uploads the meshes that
//     came back (newest wins: see MeshingQueue), and destroys those of chunks that are
//     now empty and of bodies that are gone;
//   - adds an instance per chunk mesh to the RenderList, after "Collect meshes".
// Or, with VoxelRendering::octrees, it makes no meshes: each body is one sparse octree
// (voxel::OctreeBuilder, ADR 0045), of which an edit makes only the chunks it touched again.
// It runs alone: it uses the renderer, which is not thread-safe.
//
// Edits are not saved: a world file keeps the sandbox.Voxels component, and loading it
// generates the voxels again (ADR 0016).
#pragma once

#include <plato/assets/asset_handle.hpp>
#include <plato/core/result.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/render/renderer.hpp>
#include <plato/voxel/meshing_queue.hpp>
#include <plato/voxel/octree_builder.hpp>
#include <plato/voxel/voxel_body.hpp>

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace plato::reflect {
class TypeRegistry;
}

namespace sandbox {

using namespace plato;

/// sandbox.Voxels (saved): a voxel body, from its definition.
struct Voxels {
    std::string body;     ///< a plato.VoxelBody asset name
    std::string material; ///< a plato.Material asset name
    vec3 tint{1.0F};
};

/// A Voxels entity's voxels, generated from its definition (never saved).
struct VoxelBody {
    u64 id = 0;       ///< its meshes in VoxelRendering; new each time it is generated (0: none)
    std::string name; ///< the Voxels::body it was made for: another name makes it again
    /// Kept while it loads, and when its load failed: a fixed file is generated then.
    assets::AssetHandle<voxel::VoxelBodyDef> def = {};
    u32 version = 0; ///< of the definition the voxels came from (0: none yet)
    /// Shared with physics (plato.VoxelCollider), which reads it each tick.
    std::shared_ptr<voxel::VoxelVolume> volume = std::make_shared<voxel::VoxelVolume>();
    std::shared_ptr<const std::vector<vec3>> colors = {}; ///< by voxel id
};

/// The ray under the mouse and what to do with it, from the app each frame.
struct VoxelCursor {
    bool active = false; ///< false: the mouse is on the UI, or there is no window
    dvec3 origin{0.0};   ///< in the render frame (the camera's; RenderFrame)
    dvec3 direction{0.0, 0.0, -1.0};
    bool carve = false;
    bool build = false;
    f64 brush_radius = 1.5; ///< voxels
};

/// The voxel a cursor ray hit.
struct VoxelHover {
    ecs::Entity entity = ecs::null_entity;
    ivec3 voxel{0};
    ivec3 normal{0};
    voxel::VoxelId id = voxel::empty_voxel;
    f64 distance = 0.0; ///< metres from the ray's origin
};

/// Meshes and counters for the voxel bodies, kept across scene loads.
struct VoxelRendering {
    struct Shown {
        render::MeshHandle mesh;
        u64 ticket = 0;
        u32 triangles = 0;
    };
    using ChunkMeshes = std::unordered_map<ivec3, Shown, voxel::ChunkHash>;

    /// A body's voxels as one octree.
    struct ShownOctree {
        voxel::OctreeBuilder builder;
        render::OctreeHandle octree;
        ivec3 origin{0}; ///< the voxel at its first corner
        u32 levels = 0;
        usize nodes = 0;
    };

    bool octrees = false;                        ///< draw bodies as octrees; may change at any time
    std::unordered_map<u64, ShownOctree> trees;  ///< by VoxelBody::id, if so
    std::unique_ptr<voxel::MeshingQueue> queue;  ///< made on first use, on the job system
    std::unordered_map<u64, ChunkMeshes> bodies; ///< by VoxelBody::id
    u64 next_body = 1;
    std::optional<VoxelHover> hover;

    // For the stats panel.
    u64 trees_made = 0;
    f64 tree_ms = 0.0; ///< summed over trees_made
    u64 meshes_made = 0;
    f64 mesh_ms = 0.0;     ///< summed over meshes_made, on the workers
    f64 generate_ms = 0.0; ///< the last body generated
    u32 edits = 0;
};

/// Registers sandbox.Voxels (and plato.VoxelBody, plato.VoxelType).
Result<> register_voxel_types(reflect::TypeRegistry& types);
/// Adds sandbox.Voxels to the components world files hold.
Result<> add_voxel_components(ecs::ComponentTypes& components);
/// The resources the voxel systems use.
void init_voxels(ecs::World& world);
/// "Voxel generation" (Input): headless too, as physics needs the voxels.
void add_voxel_generation(ecs::Schedule& schedule);
/// "Voxel bodies" (Extract, after "Collect meshes"). Rendering only.
void add_voxel_systems(ecs::Schedule& schedule);
/// Voxel counters for the stats panel.
void voxel_stats_ui(ecs::World& world);

} // namespace sandbox
