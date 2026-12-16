// The sandbox scene as entities, components and systems.
//
// The scene is data: the world file sandbox.scene (assets/sandbox/scene.world.json), with
// the prefabs in assets/sandbox/prefabs. Edit and save the file while the sandbox runs
// and the scene is rebuilt from it; a file that fails to load leaves the scene as it was.
// F5 saves the running world to saves/quicksave.world.json beside the executable, F9
// loads it back.
//
// The ship's tuning is data too: sandbox.ship (assets/sandbox/ship.def.json, a
// sandbox.ShipDef), which the ship's ShipTuning names. Edits apply within a second.
//
// Entities (from the file):
//   - a ship (Newtonian: thrust, velocity, no friction) with two engine pods as
//     children; a boost leaves a puff of exhaust (the prefab sandbox.prefabs.puff) that drifts
//     and expires;
//   - a spinning cube carrying three "moons" (children, so they turn with it); one moon
//     spins too and carries a tiny satellite of its own (a third level);
//   - a field of static rocks, and a 2 km box 20 km away.
//
// Systems, by phase (in brackets: the stages that run at once with a job system):
//   Input    Ship controls | Scripted thrust (headless)
//   Sim      [Store previous transforms, Ship tuning] [Ship commands]
//            [Exhaust, Ship thrust] [Integrate velocity] [Spin, Expire]
//   PostSim  Update world transforms
//   Extract  Collect meshes
//   Render   Draw
//
// Systems talk only through components, world resources and events: ShipControls and
// ShipCommand events (input -> simulation), Boosted events (Ship commands -> Exhaust),
// RenderList (extract -> draw), DrawRequest (what the app wants drawn this frame, and
// the renderer to draw it with). Structural changes (a ship's derived components, puffs
// coming and going) go through each system's context.commands(). Every system declares
// what it reads and writes (add_scene_systems), which is what lets stages run at once.
#pragma once

#include <plato/assets/asset_ref.hpp>
#include <plato/core/result.hpp>
#include <plato/core/units.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/platform/actions.hpp>
#include <plato/render/renderer.hpp>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace plato::reflect {
class TypeRegistry;
}

namespace sandbox {

using namespace plato;
using namespace plato::literals;

// --- Definitions ---------------------------------------------------------------------

/// The ship's tuning: the asset sandbox.ship. The defaults are only what a file that
/// leaves a value out gets.
///
/// Version 2: version 1 had a start_position, which now comes from where the scene puts
/// the ship.
struct ShipDef {
    f64 mass = 1.0_tonne;         ///< kg
    f64 max_thrust = 2000.0;      ///< N
    f64 boost_delta_v = 10.0_mps; ///< m/s per boost

    /// Positive mass; thrust and boost not negative. Run on every load and reload.
    [[nodiscard]] Result<> validate() const;
};

/// Registers the sandbox's definitions and saved components: sandbox.ShipDef,
/// sandbox.Velocity, sandbox.Spin, sandbox.Model, sandbox.ShipTuning, sandbox.Lifetime.
Result<> register_types(reflect::TypeRegistry& types);
/// The components a world file may hold and a save writes: plato.Transform and the
/// sandbox's. Register the types first.
Result<> add_components(ecs::ComponentTypes& components);

// --- Components ----------------------------------------------------------------------
//
// Saved (in world files): Velocity, Spin, Model, ShipTuning, Lifetime.
// Derived at run time: Ship, ShipControls.

/// What an entity looks like: a mesh by name ("cube", "box" or "ship"), tinted.
struct Model {
    std::string mesh;
    vec3 tint{1.0F};
};

struct Velocity {
    dvec3 linear{0.0}; ///< m/s, in the parent's frame (the world's, for a root).
};

/// A constant angular velocity, rad/s, in the parent's frame.
struct Spin {
    dvec3 angular_velocity{0.0};
};

/// Removed when the time runs out (the system "Expire").
struct Lifetime {
    f64 seconds = 1.0;
};

/// Makes an entity a ship, tuned by a ShipDef: "def": "sandbox.ship". "Ship tuning"
/// gives it Ship and ShipControls, and copies the definition into Ship again whenever
/// it is reloaded.
struct ShipTuning {
    assets::AssetRef<ShipDef> def;
};

/// The ship's values in use: the definition's, and where it started.
struct Ship {
    f64 mass = 0.0;          ///< kg
    f64 max_thrust = 0.0;    ///< N
    f64 boost_delta_v = 0.0; ///< m/s per boost
    ecs::Transform start;    ///< where a reset puts it: where the scene put it
};

/// Written by the Input phase: -1..1 per axis.
struct ShipControls {
    dvec3 thrust{0.0};
};

// --- Resources -----------------------------------------------------------------------

// --- Events (tick events: read by the simulation) -------------------------------------

/// One-off commands from input (or the stats panel), read by the next tick.
enum class ShipCommand : u8 { Boost, Reset };

/// A ship boosted: where it was, how fast it was moving before, and which way it went.
struct Boosted {
    dvec3 position{0.0};
    dvec3 velocity{0.0};
    dvec3 direction{0.0};
};

/// Set by the app before the Input phase: while the mouse flies the camera, the keys
/// are the camera's.
struct InputFocus {
    bool camera_flying = false;
};

/// This frame's meshes, interpolated. Written by Extract, read by Render.
struct RenderList {
    std::vector<render::MeshInstance> instances;
};

/// What systems need to reach assets and spawn prefabs. Set by the app.
struct SceneServices {
    assets::AssetRegistry* assets = nullptr;
    const ecs::ComponentTypes* components = nullptr;
    assets::AssetHandle<ecs::PrefabDef> puff; ///< left by a boost; none if it failed to load

    [[nodiscard]] ecs::SpawnContext spawn_context() const {
        return {.components = components, .assets = assets};
    }
};

/// Meshes by the names Model uses. Empty when headless.
struct MeshLibrary {
    std::map<std::string, render::MeshHandle, std::less<>> meshes;
};

/// Filled by the app each frame before the Render phase.
struct DrawRequest {
    render::Renderer* renderer = nullptr;
    render::Camera camera;
    render::Overlay* overlay = nullptr;
    vec4 background_color{0.0F, 0.0F, 0.0F, 1.0F};
    vec4 nebula_tint{0.0F};
    std::optional<Error> error; ///< Set by Draw if the renderer failed.
};

// --- The scene -----------------------------------------------------------------------

constexpr ActionId reset_action = "ship.reset"_action;
constexpr ActionId boost_action = "ship.boost"_action;
constexpr ActionId thrust_x_action = "ship.thrust_x"_action;
constexpr ActionId thrust_y_action = "ship.thrust_y"_action;

/// The meshes Model names, uploaded once at start-up: "cube" (a different colour on
/// each face), "box" (a white unit cube, tinted per instance) and "ship".
[[nodiscard]] std::optional<MeshLibrary> create_meshes(render::Renderer& renderer);

/// Adds the scene's resources to an empty world. Load a scene next.
void init_world(ecs::World& world, ActionMap actions, SceneServices services, MeshLibrary meshes);

/// Replaces the world's entities with a world file's. Returns the ship: the scene must
/// have exactly one entity with ShipTuning, and its definition must load. On failure
/// the world is unchanged.
[[nodiscard]] Result<ecs::Entity> load_scene(ecs::World& world, const ecs::WorldDef& scene);

/// `scripted`: full thrust along +x instead of reading input (the headless check).
/// `rendering`: add the Extract and Render systems.
void add_scene_systems(ecs::Schedule& schedule, bool scripted, bool rendering);

} // namespace sandbox
