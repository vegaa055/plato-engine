// Reference frames in a world: entities that are frames, and the tree they make.
//
// An entity with a plato.ReferenceFrame component is the origin of a frame. Its
// descendants are in that frame: their world transforms are relative to it, not to
// the world's origin (ecs::FrameOrigin), so they stay small and exact however far
// away the frame is. The entity hierarchy is the frame tree:
//
//   { "name": "far moon",
//     "components": { "plato.Transform": { "position": [-8000, 3000, -18000] },
//                     "plato.ReferenceFrame": { "extent": 6000 } },
//     "children": [
//       { "name": "far moon surface",
//         "components": { "plato.ReferenceFrame": { "angular_velocity": [0, 0.02, 0],
//                                                   "extent": 3000 } },
//         "children": [ { "name": "outpost", ... } ] } ] }
//
// A frame's own motion is part of the component: "Move frames" moves it by `velocity`
// and spins it by `angular_velocity` each tick, unless the frame is a body's on rails: then
// its plato.Orbit moves it (rails.hpp). One that gravity moves (plato.GravityAffected, nbody.hpp)
// leaves `velocity` 0: the tree takes gravity's. Each tick "Build frames" snapshots the tree into
// the Frames resource; for drawing, Frames::build(registry, alpha) gives one interpolated between
// ticks like everything else.
//
// Frames converts between frames named by entity (null_entity: the world's): whole
// transforms, points, directions, states. To draw, put everything in the camera's
// frame first: both are then near each other and small (ADR 0019).
#pragma once

#include <plato/core/result.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world.hpp>
#include <plato/sim/frame_tree.hpp>

#include <unordered_map>
#include <vector>

namespace plato::reflect {
class TypeRegistry;
}
namespace plato::ecs {
class ComponentTypes;
class Schedule;
} // namespace plato::ecs

namespace plato::sim {

/// plato.ReferenceFrame: makes its entity the origin of a frame.
struct ReferenceFrame {
    /// How the origin moves (m/s) and the axes turn (rad/s), in the space the entity's
    /// Transform is in: its parent's (the enclosing frame's, when that is its parent).
    /// Turning: body-fixed, a rotating frame. Not turning: inertial.
    dvec3 velocity{0.0};
    dvec3 angular_velocity{0.0};
    /// Metres from the origin within which travellers (the camera) enter the frame,
    /// leaving beyond FrameTree::leave_factor times that. 0: only put there on purpose.
    f64 extent = 0.0;

    [[nodiscard]] Result<> validate() const;
};

/// The frames of a world at one moment: the tree, and which entity each frame is.
class Frames {
public:
    /// Every ReferenceFrame entity in `registry`, placed by its world transform
    /// interpolated `alpha` of the way from the previous tick to the latest (1: the
    /// latest; 0 and up for drawing between ticks).
    [[nodiscard]] static Frames build(const ecs::Registry& registry, f64 alpha = 1.0);
    /// Every ReferenceFrame entity placed where its local transforms put it now: valid in
    /// the middle of a tick, after something moved them, before "Build frames" runs.
    [[nodiscard]] static Frames now(const ecs::Registry& registry);

    [[nodiscard]] const FrameTree& tree() const noexcept { return tree_; }
    /// The frame an entity defines; the root for null_entity or a non-frame.
    [[nodiscard]] FrameId id(ecs::Entity frame) const;
    /// The entity a frame is; null_entity for the root.
    [[nodiscard]] ecs::Entity entity(FrameId frame) const;
    /// Every frame entity, parents before children.
    [[nodiscard]] const std::vector<ecs::Entity>& entities() const noexcept { return entities_; }
    [[nodiscard]] std::string name(ecs::Entity frame) const;

    /// Frame `from` as a transform in frame `to` (unit scale): transform_point() with
    /// it places a point from `from` in `to`. Exact between nearby frames, however far
    /// they both are from the world's origin.
    [[nodiscard]] ecs::Transform pose(ecs::Entity from, ecs::Entity to) const;
    /// A transform in frame `from`, in frame `to` (scale kept).
    [[nodiscard]] ecs::Transform transform(const ecs::Transform& transform, ecs::Entity from,
                                           ecs::Entity to) const;
    [[nodiscard]] dvec3 point(const dvec3& position, ecs::Entity from, ecs::Entity to) const;
    [[nodiscard]] dvec3 direction(const dvec3& direction, ecs::Entity from, ecs::Entity to) const;
    /// With the frames' motion: a velocity measured in `from`, measured in `to`.
    [[nodiscard]] StateVector state(const StateVector& state, ecs::Entity from,
                                    ecs::Entity to) const;
    [[nodiscard]] Motion motion(const Motion& motion, ecs::Entity from, ecs::Entity to) const;

    /// The frame something at `position` in `in` belongs to (FrameTree::locate).
    struct Located {
        ecs::Entity frame = ecs::null_entity;
        dvec3 position{0.0};
    };
    [[nodiscard]] Located locate(const dvec3& position, ecs::Entity in) const;

private:
    [[nodiscard]] static Frames build(const ecs::Registry& registry, f64 alpha, bool now);

    FrameTree tree_;
    std::vector<ecs::Entity> entities_; ///< by FrameId - 1
    std::unordered_map<ecs::Entity, FrameId> ids_;
};

/// Puts an entity's and its descendants' world transforms, latest and previous, through
/// `change` (Frames::pose of the old frame in the new): the frame they are measured in has
/// changed under them. Interpolation then draws them going on from where they were.
void change_frame(ecs::Registry& registry, ecs::Entity entity, const ecs::Transform& change);

/// Makes an entity a child of `frame` (null: the world), where it is now: its Transform
/// and world transforms re-expressed with `frames`, which must hold both frames as they
/// are now. Its velocities are the caller's to convert (Frames::motion).
[[nodiscard]] Result<> move_into_frame(ecs::World& world, ecs::Entity entity, ecs::Entity frame,
                                       const Frames& frames);

/// Registers plato.ReferenceFrame, plato.IntegratorDef, and the gravity (nbody.hpp) and
/// rail (rails.hpp) components.
[[nodiscard]] Result<> register_types(reflect::TypeRegistry& types);
/// Lets world files hold plato.ReferenceFrame and the gravity and rail components
/// (register_types first).
[[nodiscard]] Result<> add_components(ecs::ComponentTypes& components);
/// Makes every ReferenceFrame entity an ecs::FrameOrigin (now and as they are added or
/// removed) and adds the Frames and Celestials resources. Call once per world, before loading one.
void init_frames(ecs::World& world);

/// Moves and turns every frame by its ReferenceFrame over `dt` seconds.
void move_frames(ecs::World& world, f64 dt);
/// Sim "Move frames" (move_frames) and PostSim "Build frames" (the Frames resource,
/// after "Update world transforms": add those first, with ecs::add_transform_systems).
void add_frame_systems(ecs::Schedule& schedule);

} // namespace plato::sim
