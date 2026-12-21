// The sandbox's damage: what impacts (plato::physics::Impact, ADR 0029) do to what they hit.
//
// "Impacts" (PostSim) reads each tick's impacts and, for each side of each:
//   - a voxel body (sandbox.Voxels with its voxels generated) is cratered. The impact's
//     energy breaks loose E / strength cubic metres, by the strength of the voxel type
//     struck (plato.VoxelType), as a sphere sunk half its radius below the point: a
//     bowl. Less than one voxel's worth breaks nothing. The voxels carved come back as debris: up
//     to 8 small rigid bodies (sandbox.prefabs.debris) thrown out of the crater, of the struck
//     voxel's colour, that expire after a while (sandbox.Lifetime). Debris breaks no voxels, so one
//     crater does not set off another.
//   - a sandbox.Hull loses E / strength of its integrity. At 0 it is broken: a craft's
//     controls go dead (its plato.CraftControls are removed).
// The edits reach physics through the voxels' plato.VoxelCollider, and the meshes
// through "Voxel bodies", like the cursor's.
#pragma once

#include <plato/assets/asset_handle.hpp>
#include <plato/core/random.hpp>
#include <plato/core/result.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/world_file.hpp>

namespace plato::reflect {
class TypeRegistry;
}

namespace sandbox {

using namespace plato;

/// sandbox.Hull (saved): how much an entity can take.
struct Hull {
    f64 strength = 1e6;  ///< J: the impact energy that would break it whole
    f64 integrity = 1.0; ///< 1: whole; 0: broken
};

/// sandbox.Debris (saved): broken loose by an impact. It breaks nothing itself.
struct Debris {
    f64 energy = 0.0; ///< J, of the impact that threw it
};

/// What "Impacts" has done, and what it needs.
struct DamageState {
    assets::AssetHandle<ecs::PrefabDef> debris; ///< loaded on first use
    bool asked = false;
    Pcg32 random{0x5eed};
    // For the stats panel.
    u32 impacts = 0;
    u32 craters = 0;
    u32 debris_thrown = 0;
    f64 hardest = 0.0; ///< J
};

/// Registers sandbox.Hull and sandbox.Debris.
Result<> register_damage_types(reflect::TypeRegistry& types);
/// Lets world files hold sandbox.Hull and sandbox.Debris.
Result<> add_damage_components(ecs::ComponentTypes& components);
void init_damage(ecs::World& world);
/// "Impacts" (PostSim): after "Rigid bodies", whose events it reads.
void add_damage_systems(ecs::Schedule& schedule);
/// Impact counters for the stats panel.
void damage_stats_ui(ecs::World& world);

} // namespace sandbox
