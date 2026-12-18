// Transforms: where an entity is, relative to its parent, and where that puts it in
// the world.
//
//   Transform               local: relative to the parent, or to the world for a root.
//                           The one systems write.
//   WorldTransform          derived each tick by update_world_transforms() (PostSim).
//   PreviousWorldTransform  the world transform one tick earlier, saved by
//                           store_previous_transforms() at the start of each tick, so
//                           rendering can interpolate: interpolate(previous, world, alpha).
//
// World adds the two derived components whenever a Transform is added, and removes
// them with it.
//
// "World" means the entity's reference frame: an ancestor marked FrameOrigin starts a
// frame of its own, and its descendants' world transforms are relative to it rather
// than to the world's origin (sim::ReferenceFrame marks them; ADR 0019). Positions
// then stay small and exact near a frame however far it is from the origin. With no
// frames in a world, everything is in the world's one frame, as before.
//
// Everything is double: position (metres), rotation and scale. A child's offset can be
// planet-sized (a moon), and the simulation integrates orientations in double; float
// starts at the GPU boundary (camera-relative), never earlier. Scale is per-axis and
// applied before rotation; under a rotated parent, non-uniform scales compose
// approximately (a sheared child cannot be represented), as in most engines.
#pragma once

#include <plato/core/math.hpp>
#include <plato/ecs/world.hpp>

namespace plato::ecs {

struct Transform {
    dvec3 position{0.0};
    dquat rotation{1.0, 0.0, 0.0, 0.0};
    dvec3 scale{1.0};

    friend bool operator==(const Transform&, const Transform&) = default;
};

struct WorldTransform {
    Transform value;
};

struct PreviousWorldTransform {
    Transform value;
};

/// The origin of a reference frame: descendants' world transforms are relative to
/// this entity's position and rotation (not its scale, which stays its own). Its own
/// WorldTransform is relative to the frame it is in. Derived, never saved: whatever
/// defines frames (sim::ReferenceFrame) adds and removes it.
struct FrameOrigin {};

/// The frame `entity` is in: its nearest ancestor that is a FrameOrigin (not itself),
/// or null_entity for the world's own frame.
[[nodiscard]] Entity frame_of(const Registry& registry, Entity entity);

/// `local` placed in `parent`'s space: scale, then rotate, then translate.
[[nodiscard]] Transform compose(const Transform& parent, const Transform& local) noexcept;
/// The inverse of compose(): the local transform that puts a child at `world` under a
/// parent at `parent_world`. Exact when the parent's scale is uniform.
[[nodiscard]] Transform relative_to(const Transform& parent_world, const Transform& world) noexcept;
/// A point in local space, in the parent's (or the world's) space.
[[nodiscard]] dvec3 transform_point(const Transform& transform, const dvec3& point) noexcept;
/// Linear in position and scale, spherical (shortest arc) in rotation.
[[nodiscard]] Transform interpolate(const Transform& from, const Transform& to, f64 alpha) noexcept;

/// For rendering: the world transform `alpha` of the way from the previous tick to the
/// latest. An entity without a previous transform (created this tick) is shown where
/// it is.
[[nodiscard]] Transform interpolated_world_transform(const Registry& registry, Entity entity,
                                                     f64 alpha);

/// The world transform computed from the local transforms of the entity and its
/// ancestors up to its frame (frame_of), now. Unlike WorldTransform, valid straight
/// after an edit. An entity without a Transform counts as the identity.
[[nodiscard]] Transform compute_world_transform(const Registry& registry, Entity entity);

/// Writes every WorldTransform from the local transforms, parents before children.
/// O(entities). The PostSim system "Update world transforms" calls it.
void update_world_transforms(World& world);
/// Copies every WorldTransform to PreviousWorldTransform. The first Sim system,
/// "Store previous transforms", calls it.
void store_previous_transforms(World& world);
/// Places an entity and its descendants where their local transforms put them now:
/// computes their world transforms and makes the previous ones equal, so they appear
/// there with no interpolated streak. For entities just spawned or moved instantly.
void settle(World& world, Entity root);
/// Moves an entity without interpolating: sets its local transform and settles it and
/// its descendants. For resets and spawns at a distance.
void teleport(World& world, Entity entity, const Transform& local);

} // namespace plato::ecs
