// Planets with ground in the sandbox (ADR 0035): an entity with sandbox.Terrain names a
// plato.Terrain asset, and its surface is drawn in patches chosen by distance, from orbit
// down to standing on it.
//
// Each frame "Terrain" (Extract) loads what is new or was edited, takes in the patches the
// worker threads have made, asks each planet's PatchTree which to draw and which to make
// next, and frees those long unused. It runs alone: it uses the renderer.
//
// The entity's scale is not used: a terrain's radius is its definition's, in metres.
#pragma once

#include <plato/assets/asset_handle.hpp>
#include <plato/core/result.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world.hpp>
#include <plato/render/renderer.hpp>
#include <plato/terrain/patch_queue.hpp>
#include <plato/terrain/patch_tree.hpp>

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

struct RenderFrame;

/// sandbox.Terrain (saved): a planet's ground, from its definition.
struct Terrain {
    std::string terrain; ///< a plato.Terrain asset name
    /// A patch is split nearer than this many times its size: more is finer everywhere.
    f64 detail = 4.0;

    [[nodiscard]] Result<> validate() const;
};

/// One planet's ground, on the CPU and the GPU.
struct TerrainPlanet {
    u64 id = 0;       ///< its patches' owner in the queue: new each time it is made
    std::string name; ///< the Terrain::terrain it was made for
    assets::AssetHandle<terrain::TerrainDef> def = {};
    u32 version = 0; ///< of the definition it was made from (0: none yet)
    std::shared_ptr<const terrain::Surface> surface = {}; ///< null: not loaded, or it failed
    f64 unit = 1.0;                                       ///< terrain::grid_unit
    std::optional<terrain::PatchTree> tree = {};
    std::unordered_map<terrain::PatchKey, render::TerrainPatchHandle, terrain::PatchKeyHash>
        patches = {};
    std::vector<render::TerrainPatchView> shown = {}; ///< this frame's
    // For the stats panel.
    u32 off_screen = 0;
    u32 beyond_horizon = 0;
    u32 deepest = 0;
    usize wanted = 0;
};

/// Every planet's ground (a resource).
struct TerrainRendering {
    std::unique_ptr<terrain::PatchQueue> queue; ///< made on first use, on the job system
    std::unordered_map<ecs::Entity, TerrainPlanet> planets;
    std::vector<render::TerrainView> views; ///< to draw this frame
    u64 next_planet = 1;
    u64 patches_made = 0;
    f64 make_ms = 0.0;   ///< summed over patches_made, on the workers
    f64 select_ms = 0.0; ///< the last frame's choosing, for all planets
};

/// The ground nearest to somewhere, for its size.
struct GroundNear {
    dvec3 centre{0.0};              ///< the planet's, in the render frame
    dvec3 up{0.0, 1.0, 0.0};        ///< away from it, unit
    f64 altitude = 0.0;             ///< above the ground (or the sea), metres
    f64 radius = 1.0;               ///< the planet's
    dquat axes{1.0, 0.0, 0.0, 0.0}; ///< the planet's axes in the render frame
};

/// Registers sandbox.Terrain and plato.Terrain.
Result<> register_terrain_types(reflect::TypeRegistry& types);
Result<> add_terrain_components(ecs::ComponentTypes& components);
void init_terrain(ecs::World& world);
/// "Terrain" (Extract). Rendering only.
void add_terrain_systems(ecs::Schedule& schedule);
/// The ground nearest to `position` (in the render frame), `alpha` of the way through the
/// latest tick. None while no terrain has loaded.
[[nodiscard]] std::optional<GroundNear> ground_near(const ecs::World& world, const dvec3& position,
                                                    f64 alpha);
/// Where a planet's centre and axes are, in the render frame, `alpha` of the way through the
/// latest tick; its scale is 1.
[[nodiscard]] ecs::Transform planet_place(const ecs::Registry& registry,
                                          const RenderFrame& render_frame, ecs::Entity entity,
                                          f64 alpha);
/// The radius of an entity's terrain, loading its definition if need be; 0 without one.
[[nodiscard]] f64 terrain_radius(const ecs::World& world, ecs::Entity entity);
/// The stats panel's "Terrain" section. Nothing without a terrain.
void terrain_ui(ecs::World& world);

} // namespace sandbox
