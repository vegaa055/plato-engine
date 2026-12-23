// Rigid bodies: definitions, the component, and the systems that move them (ADR 0026).
//
// A rigid body is an entity with a plato.Transform and a plato.RigidBody, which names a
// plato.RigidBodyDef. The definition says how it moves (dynamic, kinematic or static),
// what it is made of, and its collider: a plato.ColliderDef, one or more spheres,
// boxes, capsules and cylinders in the body's axes.
//
//   init_physics(world, {.assets = &registry});
//   add_physics_systems(schedule);           // after the sim systems
//
// Jolt Physics does the work, in double precision and the same on every platform; this
// header does not show it. Each reference frame that holds rigid bodies has a space of
// its own, in the frame's coordinates, and a body's parent must be that frame (or it
// has none, and is in the world's).
//
// Gravity (ADR 0027): each space is a bubble that falls freely with its frame. Its
// bodies feel the sources inside the bubble in full (the frame's own body, and the
// sources within the frame) and every other source as a tide: the difference between its
// pull on them and on the frame's origin, to first order. A turning frame adds the
// centrifugal and Coriolis terms. The bubble's frame is the space's, or the frame it sits
// at the origin of (a body's turning surface sits at the body's); the world's space is
// inertial and feels every source in full. A frame carried round by a turning frame,
// away from its origin, does not fall freely: its bodies are refused.
//
// Collision (ADR 0029, collision.hpp): a body may be voxels (plato.VoxelCollider), rebuilt
// chunk by chunk as they are edited, and bodies that begin to touch are reported as
// plato::physics::Impact events.
//
// Joints (ADR 0031, joints.hpp): plato.Joint entities hold bodies together (fixed, hinge,
// point, distance), and may break; plato.DockingPort bodies dock with each other.
//
// On rails and off (ADR 0030): a body with a plato.RailSwitch and an Orbit or a Coast
// (sim/rails.hpp) is on its rails far from every plato.Focus, and a rigid body near one.
// "Rail switch" (PostSim) hands it from one to the other at the end of a tick, its state
// carried across; physics leaves it alone while it is on its rails.
//
// Each tick "Rigid bodies" reads what changed since it last wrote: a new or removed
// body, a moved plato.Transform (a teleport), a new velocity, a scale or a reloaded
// definition. It then steps the spaces, splitting a long tick into normal ones, and
// writes back each body's position, rotation and velocities. Positions are doubles;
// rotations and velocities are single precision inside Jolt.
#pragma once

#include <plato/assets/asset_ref.hpp>
#include <plato/core/jobs.hpp>
#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/world.hpp>
#include <plato/physics/collision.hpp>
#include <plato/physics/craft.hpp>
#include <plato/physics/ground.hpp>
#include <plato/physics/joints.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/time_warp.hpp>

#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace plato::assets {
class AssetRegistry;
}
namespace plato::terrain {
class SurfaceLibrary;
}

namespace plato::physics {

/// One solid of a collider, placed in the body's axes.
struct ColliderShape {
    std::string kind = "box"; ///< sphere, box, capsule or cylinder
    f64 radius = 0.5;         ///< m: sphere, capsule, cylinder
    dvec3 half_extents{0.5};  ///< m: box
    f64 half_height = 0.5;    ///< m: capsule and cylinder, half the length along y
    dvec3 position{0.0};      ///< m, in the body's axes
    dquat rotation{1.0, 0.0, 0.0, 0.0};
    f64 density = 0.0; ///< kg/m^3; 0: the body's

    bool operator==(const ColliderShape&) const = default;
    [[nodiscard]] Result<> validate() const;
};

/// plato.ColliderDef: a body's solid shape.
struct ColliderDef {
    std::vector<ColliderShape> shapes; ///< at least one

    [[nodiscard]] Result<> validate() const;
};

/// plato.RigidBodyDef: how a body moves, and what it is made of.
struct RigidBodyDef {
    std::string motion = "dynamic"; ///< dynamic, kinematic (moves only as told) or static
    /// Its solid; may be empty for a voxel body (plato.VoxelCollider), whose voxels are.
    assets::AssetRef<ColliderDef> collider;
    f64 density = 1000.0; ///< kg/m^3, of the shapes that do not give their own
    /// kg; 0: from the shapes' volumes and densities. Otherwise the inertia is scaled with
    /// it, the shapes' densities giving only its distribution.
    f64 mass = 0.0;
    f64 friction = 0.5;
    f64 restitution = 0.0;            ///< 0: no bounce; 1: elastic
    f64 linear_damping = 0.0;         ///< 1/s: dv/dt = -c v. Space has no air: 0
    f64 angular_damping = 0.0;        ///< 1/s
    f64 max_speed = 10'000.0;         ///< m/s, relative to its frame
    f64 max_spin = 47.0;              ///< rad/s
    bool gyroscopic = true;           ///< free spin as it is (the tennis-racket flip); off: simpler
    bool can_sleep = true;            ///< rest when still, until something touches it
    std::string quality = "discrete"; ///< discrete, or continuous (fast bodies do not tunnel)

    [[nodiscard]] Result<> validate() const;
};

/// plato.RigidBody: an entity moved by physics. The velocities are its centre of mass's,
/// in its frame's axes; set them to push it, read them to see how it moves.
struct RigidBody {
    assets::AssetRef<RigidBodyDef> def;
    dvec3 velocity{0.0};         ///< m/s
    dvec3 angular_velocity{0.0}; ///< rad/s

    bool operator==(const RigidBody&) const = default;
};

/// Registers plato.ColliderDef, plato.RigidBodyDef and plato.RigidBody, the craft types
/// (craft.hpp): plato.ThrusterDef, plato.FlightAssistDef, plato.CraftDef, plato.Craft and
/// plato.CraftControls, plato.Joint and plato.DockingPort (joints.hpp), and
/// plato.GroundCollider (ground.hpp), whose definitions need terrain::register_types too.
[[nodiscard]] Result<> register_types(reflect::TypeRegistry& types);
/// Lets world files hold plato.RigidBody, plato.Craft, plato.CraftControls, plato.Joint,
/// plato.DockingPort, plato.GroundCollider and plato.Key (ecs/key.hpp, which joints name
/// bodies by).
[[nodiscard]] Result<> add_components(ecs::ComponentTypes& components);

struct PhysicsDesc {
    /// Where definitions are found (required).
    assets::AssetRegistry* assets = nullptr;
    /// Bodies a space can hold, and contacts it can solve at once (Jolt's own sizing:
    /// each step sets aside room for every contact, about 1 KB each).
    u32 max_bodies = 65'536;
    u32 max_contacts = 10'240;
    /// Body-steps a tick may take before time warp is held back: an awake body in a
    /// normal tick is one.
    u32 work_per_tick = 20'000;
    /// Where the ground's surfaces are found, shared with whatever else uses them (draws
    /// them, say); null: physics has its own.
    terrain::SurfaceLibrary* surfaces = nullptr;
    /// The most patches of ground one body is given: a body hundreds of metres across, or
    /// very fast, has only those nearest to it.
    u32 max_ground_patches = 1024;
};

/// Adds the PhysicsWorld and RailStats resources, and the Impact, JointBroken and Docking
/// event queues, to a world. Before add_physics_systems() runs.
void init_physics(ecs::World& world, const PhysicsDesc& desc);

/// Adds "Rigid bodies" to the Sim phase, and "Docking" and "Rail switch" to PostSim. Add
/// them after the sim systems. "Rigid bodies" sends the tick's impacts as
/// plato::physics::Impact events, and the joints that broke as JointBroken.
void add_physics_systems(ecs::Schedule& schedule);

/// A body as physics has it: its mass, and its inertia about its centre of mass.
struct MassProperties {
    f64 mass = 0.0;            ///< kg; 0 for static and kinematic bodies
    dvec3 center_of_mass{0.0}; ///< m, in its frame
    dmat3 inertia{0.0};        ///< kg m^2, in its frame's axes
};

/// What a frame's bodies add up to, measured about the frame's origin.
struct BodyTotals {
    dvec3 momentum{0.0};         ///< kg m/s
    dvec3 angular_momentum{0.0}; ///< kg m^2/s, about the origin
    f64 kinetic_energy = 0.0;    ///< J
    u32 bodies = 0;              ///< dynamic bodies counted
};

/// How many bodies are simulated, and how many of them are awake.
struct PhysicsStats {
    u32 spaces = 0;
    u32 bodies = 0;
    u32 awake = 0;
    u32 steps = 0;          ///< normal steps the latest tick took
    u32 joints = 0;         ///< simulated
    u32 ground_patches = 0; ///< of ground, there for the bodies near it (ADR 0039)
    u32 ground_made = 0;    ///< patches the latest tick made
    f64 ground_ms = 0.0;    ///< that the latest tick took to choose and make them
    u32 dug_out = 0;        ///< bodies found under the ground and set back on it, ever
};

/// The world's physics, behind Jolt.
class PhysicsWorld {
public:
    explicit PhysicsWorld(const PhysicsDesc& desc);
    ~PhysicsWorld();
    PhysicsWorld(PhysicsWorld&&) noexcept;
    PhysicsWorld& operator=(PhysicsWorld&&) noexcept;
    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    /// Brings the bodies up to date with the world, steps them `dt` (in steps of
    /// `normal_dt`, or one of `dt` if 0) and writes back where they are.
    void step(ecs::World& world, f64 dt, f64 normal_dt, JobSystem* jobs);
    /// Brings the bodies up to date with the world without stepping them: made, moved,
    /// removed. For reading mass_of() and totals() before the first step.
    void sync(ecs::World& world);

    [[nodiscard]] PhysicsStats stats() const;
    /// A body's mass properties; nullopt if physics does not simulate it (yet).
    [[nodiscard]] std::optional<MassProperties> mass_of(ecs::Entity entity) const;
    /// Totals of the dynamic bodies in `frame`'s space (null: the world's).
    [[nodiscard]] BodyTotals totals(ecs::Entity frame) const;
    /// Why physics does not simulate a body with a plato.RigidBody; empty if it does.
    [[nodiscard]] std::string refusal(ecs::Entity entity) const;
    /// Whether that refusal is a wait for something expected (its voxels, say, or its
    /// rails handing it over), which passes by itself.
    [[nodiscard]] bool waiting(ecs::Entity entity) const;
    /// Why physics does not simulate a plato.Joint; empty if it does.
    [[nodiscard]] std::string joint_refusal(ecs::Entity joint) const;
    /// Whether that is a wait (for a body not made yet), which passes by itself.
    [[nodiscard]] bool joint_waiting(ecs::Entity joint) const;
    /// Whether a simulated joint holds a body.
    [[nodiscard]] bool joined(ecs::Entity body) const;
    /// The joints that broke in the latest tick.
    [[nodiscard]] std::span<const JointBroken> broken_joints() const;
    /// The acceleration gravity and its frame's turning gave a body in its latest awake
    /// step, m/s^2 in its frame's axes; nullopt if it is not simulated, or not dynamic.
    [[nodiscard]] std::optional<dvec3> gravity_of(ecs::Entity entity) const;
    /// What a craft did in its latest step; nullopt if it is not a simulated craft.
    [[nodiscard]] std::optional<CraftStatus> craft_of(ecs::Entity entity) const;
    /// The ground nearest to `position` in `frame`; nullopt if that frame has none, or its
    /// highest mountain is more than `within` metres below. As of the latest step or sync().
    [[nodiscard]] std::optional<GroundBelow>
    ground_below(ecs::Entity frame, const dvec3& position,
                 f64 within = std::numeric_limits<f64>::infinity()) const;
    /// Why a plato.GroundCollider is not solid; empty if it is.
    [[nodiscard]] std::string ground_refusal(ecs::Entity ground) const;
    /// The latest tick's impacts, step by step, each step's in entity order.
    [[nodiscard]] std::span<const Impact> impacts() const;
    /// The longest tick the bodies can take without more than work_per_tick body-steps.
    [[nodiscard]] sim::WarpLimit warp_limit(f64 normal_dt) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// What "Rail switch" has done (ADR 0030): a resource init_physics() adds.
struct RailStats {
    u32 on_rails = 0;  ///< bodies with a plato.RailSwitch on their rails, after the latest tick
    u32 off_rails = 0; ///< and simulated in full
    u64 promotions = 0;
    u64 demotions = 0;
    /// Promoted, but physics would not take them: kept on their rails (and named in the log).
    std::set<ecs::Entity> held;
};

/// The longest tick rigid bodies allow (no limit without a PhysicsWorld).
[[nodiscard]] sim::WarpLimit physics_warp_limit(const ecs::World& world, f64 normal_dt);

} // namespace plato::physics
