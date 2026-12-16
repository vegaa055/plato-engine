// The sandbox scene as entities, components and systems.
//
// The ship's tuning is data: the asset sandbox.ship (assets/sandbox/ship.def.json, a
// sandbox.ShipDef). Edit and save it while the sandbox runs: "Ship tuning" applies the
// new values within a second (a new start position at the next reset).
//
// Entities:
//   - a ship (Newtonian: thrust, velocity, no friction) with two engine pods as
//     children;
//   - a spinning cube carrying three "moons" (children, so they turn with it); one moon
//     spins too and carries a tiny satellite of its own (a third level);
//   - a field of static boxes, and a 2 km box 20 km away.
//
// Systems, by phase:
//   Input    Ship controls | Scripted thrust (headless)
//   Sim      Store previous transforms, Ship tuning, Ship commands, Ship thrust,
//            Integrate velocity, Spin
//   PostSim  Update world transforms
//   Extract  Collect meshes
//   Render   Draw
//
// Systems talk only through components and world resources: ShipControls and
// ShipCommands (input -> simulation), RenderList (extract -> draw), DrawRequest (what
// the app wants drawn this frame, and the renderer to draw it with).
#pragma once

#include <plato/assets/asset_handle.hpp>
#include <plato/core/result.hpp>
#include <plato/core/units.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/platform/actions.hpp>
#include <plato/render/renderer.hpp>

#include <optional>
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
struct ShipDef {
    f64 mass = 1.0_tonne;                 ///< kg
    f64 max_thrust = 2000.0;              ///< N
    f64 boost_delta_v = 10.0_mps;         ///< m/s per boost
    dvec3 start_position{0.0, -6.0, 0.0}; ///< m

    /// Positive mass; thrust and boost not negative. Run on every load and reload.
    [[nodiscard]] Result<> validate() const;
};

/// Registers the sandbox's definitions and components: sandbox.ShipDef, sandbox.Ship,
/// sandbox.Velocity and sandbox.Spin.
Result<> register_types(reflect::TypeRegistry& types);

// --- Components ----------------------------------------------------------------------

struct RenderMesh {
    render::MeshHandle mesh{};
    vec3 tint{1.0F};
};

struct Velocity {
    dvec3 linear{0.0}; ///< m/s, in the parent's frame (the world's, for a root).
};

/// A constant angular velocity, rad/s, in the parent's frame.
struct Spin {
    dvec3 angular_velocity{0.0};
};

struct Ship {
    f64 mass = 0.0;          ///< kg
    f64 max_thrust = 0.0;    ///< N
    f64 boost_delta_v = 0.0; ///< m/s per boost
    ecs::Transform start;    ///< where a reset puts it
};

/// Where a ship's values come from. "Ship tuning" copies the definition into Ship when
/// its version changes (loaded, or reloaded from disk). Not serialized: a handle is a
/// live reference, not data.
struct ShipTuning {
    assets::AssetHandle<ShipDef> def;
    u32 applied = 0; ///< the definition version Ship holds
};

/// Written by the Input phase: -1..1 per axis.
struct ShipControls {
    dvec3 thrust{0.0};
};

// --- Resources -----------------------------------------------------------------------

enum class ShipCommand : u8 { Boost, Reset };

/// One-off commands from input, consumed exactly once by the next tick.
struct ShipCommands {
    std::vector<ShipCommand> pending;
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

/// The meshes the scene draws, uploaded once at start-up.
struct SceneMeshes {
    render::MeshHandle cube; ///< A different colour on each face.
    render::MeshHandle box;  ///< White unit cube, tinted per instance.
    render::MeshHandle ship;
};

[[nodiscard]] std::optional<SceneMeshes> create_scene_meshes(render::Renderer& renderer);

struct Scene {
    ecs::Entity ship = ecs::null_entity;
    ecs::Entity cube = ecs::null_entity;
};

/// Creates the entities and resources (ActionMap included). Without meshes (headless)
/// only what the simulation needs is created. `ship` must be loaded.
Scene build_scene(ecs::World& world, ActionMap actions, const std::optional<SceneMeshes>& meshes,
                  const assets::AssetHandle<ShipDef>& ship);

/// `scripted`: full thrust along +x instead of reading input (the headless check).
/// `rendering`: add the Extract and Render systems.
void add_scene_systems(ecs::Schedule& schedule, bool scripted, bool rendering);

} // namespace sandbox
