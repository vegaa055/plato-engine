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
// So are the meshes and materials: every plato.Shape asset (assets/sandbox/meshes) is
// generated and uploaded at start-up, every plato.Material (assets/sandbox/materials)
// becomes a renderer material, and Model names one of each ("sandbox.meshes.moon",
// "sandbox.materials.chalk"). Edit a file, or the definition in the inspector's
// Definitions tab, and the mesh is generated again or the material updated. Meshes can
// be imported too: a plato.ImportedMesh (assets/sandbox/models/station.mesh.json) names
// a glTF file, and its cooked .pmesh (bin/cooked, made by plato-cook at build time) is
// loaded; a stale one is cooked again first, and an edit to the glTF file or the
// definition cooks and swaps it while the sandbox runs. Textures (plato.Texture, a .ktx2
// in bin/cooked) work the same way; materials name them. A mesh cooked with what moves it
// ("animated") plays the clip its entity's Animated names.
//
// Entities (from the file):
//   - a ship (Newtonian: thrust, velocity, no friction) with two engine pods as
//     children; a boost leaves a puff of exhaust (the prefab sandbox.prefabs.puff) that drifts
//     and expires;
//   - a spinning cube carrying three moons (children, so they turn with it); one moon
//     spins too and carries a tiny satellite of its own (a third level);
//   - a field of static asteroids (eight generated variants), a big cratered one
//     turning slowly, and a 2 km moon 20 km away.
//
// The look is data as well: the scene's Environment names sandbox.environment
// (assets/sandbox/environment.env.json, a plato.Environment): the sun, its shadows, the
// fill and ambient light, the nebula and the stars.
//
// Debug drawing (F3, and the stats panel's "Debug drawing" section): a grid in the
// ship's plane, the ship's velocity (where it will be in a second) and acceleration, the
// trails of entities marked sandbox.Traced (the ship, a moon and its satellite: a
// spirograph), and on request bounding spheres and axes. The inspector's selection is
// outlined over everything.
//
// Systems, by phase (in brackets: the stages that run at once with a job system):
//   Input    Ship controls | Scripted thrust (headless)
//   Sim      [Store previous transforms, Ship tuning] [Ship commands]
//            [Exhaust, Ship thrust] [Integrate velocity] [Spin, Expire]
//   PostSim  Update world transforms, Record traces
//   Extract  Environment, Collect meshes, Terrain (terrain.hpp), Space effects (effects.hpp),
//            Voxel bodies (voxels.hpp), Debug shapes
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
#include <plato/core/file_watcher.hpp>
#include <plato/core/result.hpp>
#include <plato/core/time.hpp>
#include <plato/core/units.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/geometry/imported_mesh.hpp>
#include <plato/geometry/shape.hpp>
#include <plato/geometry/skeleton.hpp>
#include <plato/platform/actions.hpp>
#include <plato/render/renderer.hpp>
#include <plato/render/starfield.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/rails.hpp>
#include <plato/sim/scenario.hpp>
#include <plato/terrain/surface_library.hpp>
#include <plato/texture/texture.hpp>

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace plato {
class JobSystem;
}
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
/// sandbox.Velocity, sandbox.Spin, sandbox.Model, sandbox.ShipTuning, sandbox.Lifetime,
/// sandbox.Traced, sandbox.Voxels (with plato.VoxelBody), sandbox.Terrain (with
/// plato.Terrain), sandbox.OrbitLab and
/// sandbox.OrbitLane, and plato.ReferenceFrame and plato.IntegratorDef. Register plato.Shape and
/// plato.Material too, for the render library.
Result<> register_types(reflect::TypeRegistry& types);
/// The components a world file may hold and a save writes: plato.Transform and the
/// sandbox's. Register the types first.
Result<> add_components(ecs::ComponentTypes& components);

// --- Components ----------------------------------------------------------------------
//
// Saved (in world files): Velocity, Spin, Model, Animated, ShipTuning, Lifetime,
// Traced. Derived at run time: Ship, ShipControls, TraceHistory.

/// What an entity looks like: a mesh, its material, and a tint.
///
/// Version 2: `mesh` names a plato.Shape asset ("sandbox.meshes.box"); version 1 had
/// short names ("box"), which load as "sandbox.meshes.box". `material` names a
/// plato.Material asset; empty (or unknown) is the renderer's default, white lambert.
struct Model {
    std::string mesh;
    vec3 tint{1.0F};
    std::string material;
    /// Never drawn smaller than this across, in pixels: a planet seen from another stays a
    /// point of light. 0: as small as it is.
    f64 min_pixels = 0.0;

    [[nodiscard]] Result<> validate() const;
};

/// Plays a clip of its Model's mesh (one imported with "animated"), over and over: what it
/// shows follows from the simulated time alone, so it is saved, paused and warped with that.
struct Animated {
    std::string clip; ///< by name; empty: the first
    f64 speed = 1.0;  ///< 0: held at `start`; negative: backwards
    f64 start = 0.0;  ///< seconds into the clip at simulated time 0

    [[nodiscard]] Result<> validate() const;
};

struct Velocity {
    dvec3 linear{0.0}; ///< m/s, in the parent's frame (the world's, for a root).
};

/// Leaves a trail: the last `points` world positions, `spacing` metres apart, drawn in
/// `color` while debug drawing shows trails.
struct Traced {
    u32 points = 600;
    f64 spacing = 0.05; ///< m
    vec3 color{0.4F, 0.75F, 1.0F};

    /// 2-100 000 points; spacing not negative.
    [[nodiscard]] Result<> validate() const;
};

/// The scene's look: names a plato.Environment (its lighting, shadows and sky). The
/// first entity with one sets it; without one, the renderer's defaults. Edits to the
/// file show at once.
struct Environment {
    assets::AssetRef<render::EnvironmentDef> def;
};

/// The sun light comes from this entity (the Sun), and the sky's disc of it is as large as
/// its plato.GravitySource's radius makes it from where the camera is. The first one counts.
struct SunLight {
    bool enabled = true;
};

/// An orbit drawn as an ellipse: its plato.Orbit, or the one a body under gravity is on at
/// this moment about its sibling `around`. It shows while the orbit's size suits the view: not from
/// close to its middle, nor when it is a few pixels wide.
struct OrbitLine {
    std::string around;
    vec3 color{0.45F, 0.6F, 0.85F};
};

/// A Traced entity's trail so far (added by "Record traces"; never saved). Cleared when
/// the ship resets.
struct TraceHistory {
    render::Trail trail;
    ecs::Entity frame = ecs::null_entity; ///< the one its points are in: it starts again in another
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
    ecs::Entity piloted = ecs::null_entity; ///< the craft the keys fly instead of the ship
};

/// This frame's meshes, interpolated. Written by Extract, read by Render.
struct RenderList {
    std::vector<render::MeshInstance> instances;
    std::vector<mat4> joints; ///< those of all of them that move
    std::vector<render::OctreeInstance> octrees;
};

/// The frame everything is drawn in: the camera's (ADR 0019). The app rebuilds it each
/// frame before Extract: the frames interpolated to that frame, and the camera's.
/// Extract systems place what they draw with place() / pose_of(), so a far frame's
/// contents are drawn from numbers the size of that frame, not of the distance to it.
struct RenderFrame {
    sim::Frames frames;
    ecs::Entity frame = ecs::null_entity; ///< the camera's; null: the world's

    /// `shown` (an entity's interpolated world transform, so in the entity's frame)
    /// in the render frame.
    [[nodiscard]] ecs::Transform place(const ecs::Registry& registry, ecs::Entity entity,
                                       const ecs::Transform& shown) const;
    /// Where `entity`'s frame is in the render frame: transform_point() with it puts a
    /// world position of the entity's (a trail point, say) in the render frame.
    [[nodiscard]] ecs::Transform pose_of(const ecs::Registry& registry, ecs::Entity entity) const;
};

/// What systems need to reach assets and spawn prefabs. Set by the app.
struct SceneServices {
    assets::AssetRegistry* assets = nullptr;
    const ecs::ComponentTypes* components = nullptr;
    std::filesystem::path kernels; ///< the ephemeris's data files (plato::astro)
    std::optional<f64> date;       ///< start the real sky's worlds then instead: TDB from J2000
    /// Planets' surfaces, shared by what draws them and what lands on them.
    std::shared_ptr<terrain::SurfaceLibrary> surfaces = std::make_shared<terrain::SurfaceLibrary>();
    assets::AssetHandle<ecs::PrefabDef> puff; ///< left by a boost; none if it failed to load

    [[nodiscard]] ecs::SpawnContext spawn_context() const {
        return {.components = components, .assets = assets};
    }
};

/// How imported meshes (plato.ImportedMesh) and textures (plato.Texture) reach the renderer: from
/// their cooked files in `cooked_dir`.
struct MeshCooking {
    std::filesystem::path cooked_dir;
    /// Cook a missing or stale file first (plato::cook). Off: load the cooked file as it
    /// is, as a shipped program would (--cooked-only).
    bool cook = true;
    bool watch = false; ///< cook again when a source file changes (hot reload)
};

/// The meshes and materials Model names, and the textures those name, by asset name. Empty
/// when headless.
struct RenderLibrary {
    struct Mesh {
        /// What the mesh is made from, kept loaded (it reloads): a shape, generated...
        assets::AssetHandle<geometry::ShapeDef> shape;
        /// ...or an imported mesh, cooked.
        assets::AssetHandle<geometry::ImportedMeshDef> imported;
        std::filesystem::path definition; ///< the imported mesh's definition file
        render::MeshHandle mesh;
        u32 version = 0;              ///< of the definition the mesh was made from
        f32 radius = 0.0F;            ///< of the smallest origin-centred sphere around it
        bool sources_changed = false; ///< an imported mesh's source file was edited
        std::shared_ptr<const geometry::Rig> rig; ///< what moves it; null if nothing does
    };
    struct Texture {
        assets::AssetHandle<texture::TextureDef> def; ///< kept loaded: it reloads
        std::filesystem::path definition;
        render::TextureHandle texture;
        u32 version = 0;
        bool sources_changed = false;
    };
    struct Material {
        assets::AssetHandle<render::MaterialDef> def; ///< kept loaded: it reloads
        render::MaterialHandle material;
        u32 version = 0;
    };
    std::map<std::string, Mesh, std::less<>> meshes;
    std::map<std::string, Material, std::less<>> materials;
    std::map<std::string, Texture, std::less<>> textures;
    MeshCooking cooking;
    FileWatcher sources; ///< imported meshes' and textures' sources
    /// Source file -> the meshes and textures made from it.
    std::map<std::filesystem::path, std::set<std::string>> source_owners;
    Stopwatch since_poll;
    usize imported = 0; ///< meshes loaded from cooked files
    usize cooked = 0;   ///< of those and the textures, cooked by the sandbox (stale or missing)

    [[nodiscard]] render::MeshHandle find_mesh(std::string_view name) const;
    /// Null for an empty or unknown name: the renderer's default material.
    [[nodiscard]] render::MaterialHandle find_material(std::string_view name) const;
};

/// What debug drawing shows (the stats panel's checkboxes; F3 toggles `enabled`).
struct DebugView {
    bool enabled = true;
    bool grid = true;
    bool vectors = true; ///< the ship's velocity and acceleration
    bool trails = true;
    bool orbits = true;          ///< orbits on rails, coasting paths, spheres, Lagrange points
    bool bounds = false;         ///< a bounding sphere around every model
    bool axes = false;           ///< every model's local axes
    bool chunks = false;         ///< the bounds of every voxel chunk with a mesh
    bool shadows = true;         ///< the sun's shadows (off: as if the environment had none)
    bool cascades = false;       ///< tint each shadow cascade's region
    bool terrain_levels = false; ///< tint each level of a planet's terrain
    render::Culling culling{};   ///< what the GPU leaves out of meshes
    render::Rays rays{};         ///< what is found by tracing rays, if the GPU can
    f32 detail_pixels = 1.0F;    ///< how far off a coarser level of a mesh may be (0: none is)
    bool effects = true;         ///< air, rings, nebulae, plumes, eclipses (effects.hpp)
};

/// Filled by the app each frame before the Render phase.
struct DrawRequest {
    render::Renderer* renderer = nullptr;
    render::Camera camera;     ///< from before Extract on
    f32 aspect = 16.0F / 9.0F; ///< the picture's width over its height
    f64 lines = 720.0;         ///< and its height, pixels
    render::Overlay* overlay = nullptr;
    std::vector<render::Star> stars; ///< the sky's catalogue, if it names one
    u64 stars_version = 0;           ///< goes up when they change
    assets::AssetHandle<render::StarCatalogDef> star_catalog;
    u32 star_catalog_read = 0;       ///< the version of it `stars` holds
    std::string star_catalog_failed; ///< its name, so it is not tried again every frame
    render::Lighting lighting;
    render::Sky sky;                           ///< from the Environment; the app may then tint it
    render::Film film;                         ///< from the Environment
    f32 seconds = 0.0F;                        ///< since the last frame
    dquat sky_orientation{1.0, 0.0, 0.0, 0.0}; ///< the render frame's axes in the sky's
    f32 fade = 0.0F;                           ///< to black, 0-1
    std::string environment_failed;            ///< the Environment last logged as failing
    std::optional<Error> error;                ///< Set by Draw if the renderer failed.
};

// --- The scene -----------------------------------------------------------------------

constexpr ActionId reset_action = "ship.reset"_action;
constexpr ActionId boost_action = "ship.boost"_action;
constexpr ActionId thrust_x_action = "ship.thrust_x"_action;
constexpr ActionId thrust_y_action = "ship.thrust_y"_action;
// A piloted craft (Tab): WASD and Space/Left Ctrl move it, the arrows pitch and yaw it,
// Q/E roll it, T holds its velocity.
constexpr ActionId craft_x_action = "craft.translate_x"_action;
constexpr ActionId craft_y_action = "craft.translate_y"_action;
constexpr ActionId craft_z_action = "craft.translate_z"_action;
constexpr ActionId craft_pitch_action = "craft.pitch"_action;
constexpr ActionId craft_yaw_action = "craft.yaw"_action;
constexpr ActionId craft_roll_action = "craft.roll"_action;
constexpr ActionId craft_assist_action = "craft.hold_velocity"_action;
constexpr ActionId craft_undock_action = "craft.undock"_action;

/// Generates and uploads a mesh for every plato.Shape asset, loads (and if need be
/// cooks) one for every plato.ImportedMesh and a texture for every plato.Texture (on all of
/// `jobs`'s threads), and creates a material for every plato.Material. One that fails to load or
/// build is logged and left out: a Model naming a missing mesh draws nothing, one naming a missing
/// material draws with the default.
[[nodiscard]] RenderLibrary create_render_library(render::Renderer& renderer,
                                                  assets::AssetRegistry& assets,
                                                  MeshCooking cooking, JobSystem& jobs);

/// Rebuilds the meshes and materials whose definitions were reloaded (call after
/// AssetRegistry::update), and the imported meshes and textures whose source files changed. An old
/// mesh is destroyed once the new one is up; a mesh or material whose new definition
/// fails stays as it was. Returns how many changed.
usize refresh_render_library(RenderLibrary& library, render::Renderer& renderer);

/// Adds the scene's resources to an empty world. Load a scene next.
void init_world(ecs::World& world, ActionMap actions, SceneServices services,
                RenderLibrary library);

/// Replaces the world's entities with a world file's, its initial orbits placed
/// (plato.InitialOrbit). Returns the ship, or null if it has none (a scenario): the scene
/// can have one entity with ShipTuning, and its definition must load. On failure the
/// world is unchanged. Set the clock to the scene's time.
[[nodiscard]] Result<ecs::Entity> load_scene(ecs::World& world, const ecs::WorldDef& scene);

/// `scripted`: full thrust along +x instead of reading input (the headless check).
/// `rendering`: add the Extract and Render systems.
void add_scene_systems(ecs::Schedule& schedule, bool scripted, bool rendering);

} // namespace sandbox
