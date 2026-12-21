// World files and prefabs: entities as data.
//
// A world file lists entities. Each names its components by type, and holds its children
// inside it, so the hierarchy needs no ids:
//
//   {
//     "$type": "plato.World@1",
//     "$id": "sandbox.scene",
//     "types": { "sandbox.Spin": 1 },            // schema versions; omitted = current
//     "time": 0,                                 // simulated time it is the state at, s
//     "entities": [
//       { "name": "ship", "prefab": "sandbox.ship_prefab",
//         "components": { "plato.Transform": { "position": [0, -6, 0] } } },
//       { "name": "cube",
//         "components": { "plato.Transform": {}, "sandbox.Spin": { ... } },
//         "children": [ { "name": "moon", "components": { ... } } ] }
//     ]
//   }
//
// A prefab is the same for one entity (its root) and its children, as an asset of its
// own ("$type": "plato.Prefab@1"). An entity that names a prefab gets the prefab's
// components, name and children first. Its own components then replace the prefab's,
// and its own children are added after the prefab's. Prefabs may use prefabs.
//
// Spawning is all or nothing: if any component fails to read (an unknown type, a typo,
// a value its validate() refuses), nothing is created and the error names the entity's
// path ("cube/moon: plato.Transform: 1:2: unknown_key ...").
//
// save_world() writes a snapshot: every entity, with every saved component
// (ComponentTypes), nested as in the hierarchy. Prefab instances are written out in
// full: a snapshot keeps the data, not the link to the prefab.
#pragma once

#include <plato/assets/asset_registry.hpp>
#include <plato/core/result.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/world.hpp>

#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace plato::ecs {

/// An entity's name, for people: tools show it and error messages use it. Not unique,
/// not an identity: nothing refers to an entity by name. World files keep it as the
/// entity's "name", not as a component.
struct Name {
    std::string value;
};

/// One entity in a world file or prefab.
struct EntityDef {
    std::optional<std::string> name;
    std::optional<std::string> prefab; ///< a plato.Prefab asset to start from
    /// Component type name -> its value, as written (read once the type is known).
    std::map<std::string, glz::raw_json> components;
    std::optional<std::vector<EntityDef>> children;
};

/// Component type name -> the schema version its values are written at.
using TypeVersions = std::map<std::string, u32>;

/// plato.World: a whole world, or a scene.
struct WorldDef {
    TypeVersions types;
    /// The simulated time this is the state of the world at, s. Whoever loads or saves a
    /// world sets the clock by it, or it by the clock: what is on rails depends on it.
    f64 time = 0.0;
    std::vector<EntityDef> entities;

    /// The time finite and not negative; component names and versions well formed.
    [[nodiscard]] Result<> validate() const;
};

/// plato.Prefab: an entity, with its children, to spawn many times.
struct PrefabDef {
    TypeVersions types;
    EntityDef root;

    [[nodiscard]] Result<> validate() const;
};

/// What spawning needs.
struct SpawnContext {
    const ComponentTypes* components = nullptr;
    /// Where "prefab" names are looked up. Null: entities that use a prefab are refused.
    assets::AssetRegistry* assets = nullptr;
    /// Asked about a component of a type `components` does not know: true skips it (a
    /// program that does not draw can leave out what only drawing needs). Unset, or false:
    /// spawning fails.
    std::function<bool(std::string_view type)> skip_unknown = {};
};

/// Prefabs used inside prefabs, at most this deep (a prefab that uses itself stops here).
inline constexpr u32 max_prefab_depth = 16;

/// Creates a world file's entities, settled where they stand (no interpolation from
/// elsewhere). Returns the top-level entities, in file order.
[[nodiscard]] Result<std::vector<Entity>> spawn_world(World& world, const WorldDef& def,
                                                      const SpawnContext& context);

/// Creates a prefab's entities and returns its root, under `parent` if one is given.
/// Move it with teleport(), which takes its children along without a streak.
[[nodiscard]] Result<Entity> spawn_prefab(World& world, const PrefabDef& prefab,
                                          const SpawnContext& context, Entity parent = null_entity);

/// The whole world as a world file (a snapshot), its time left for you to set. Top-level entities
/// come in entity order (the order a load created them in), children in hierarchy order.
[[nodiscard]] Result<WorldDef> save_world(const World& world, const ComponentTypes& components);

} // namespace plato::ecs
