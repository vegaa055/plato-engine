// Collision (ADR 0029): voxel bodies, and the impacts bodies report when they meet.
//
// A voxel body is a rigid body whose solid is a voxel volume, not its definition's
// collider. Whoever makes the voxels (generation, a loaded save) gives the entity a
// plato.VoxelCollider pointing at them; its plato.RigidBody still says how it moves and
// what it is made of (density, friction). Its definition need not name a collider.
//
//   registry.emplace_or_replace<physics::VoxelCollider>(entity, volume);  // shared_ptr
//   volume->fill_sphere(center, 6.0, voxel::empty_voxel);                // carve
//   // the next step rebuilds the chunks the carve touched, and wakes what rested there
//
// Each chunk of 32^3 voxels is one part of the body's shape: its solid voxels merged into
// as few boxes as they make (voxel::solid_boxes). Each tick, if the volume's revision
// has changed, the chunks whose revision has are built again, and bodies touching them
// are woken. A dynamic voxel body weighs its voxels (each box at the definition's
// density): carving it lightens it and moves its centre of mass, not where it is. The
// definition's `mass` is not used for it, so it must be 0. The transform's scale
// stretches the voxels, in any proportion. A voxel body is not a craft, and one with no
// solid voxel is not simulated until it has one.
//
// Impacts: each step, every pair of bodies that began to touch is reported once, as a
// plato::physics::Impact event (Tick cadence) and in PhysicsWorld::impacts(): where, how
// fast they closed, and the energy that closing carried. Bodies sliding over one another
// report again as they reach new parts of each other's shapes, at little speed; bodies
// that stay in touch report nothing more.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>
#include <plato/ecs/world.hpp>
#include <plato/voxel/volume.hpp>

#include <memory>

namespace plato::physics {

/// plato.VoxelCollider (not saved): the voxels that are a rigid body's solid. Replacing
/// the pointer builds its shape again from scratch; editing the volume rebuilds the
/// chunks edited.
struct VoxelCollider {
    std::shared_ptr<const voxel::VoxelVolume> volume;
};

/// Two bodies began to touch (ADR 0029).
struct Impact {
    ecs::Entity a = ecs::null_entity; ///< the lower entity of the two
    ecs::Entity b = ecs::null_entity;
    ecs::Entity frame = ecs::null_entity; ///< whose space they are in (null: the world's)
    dvec3 point{0.0};                     ///< m, in the frame: the middle of where they touch
    dvec3 normal{0.0, 0.0, 1.0};          ///< from a towards b, in the frame's axes
    f64 speed = 0.0; ///< m/s: how fast they were closing along the normal, before it
    /// J: the kinetic energy of that closing, (1/2) m v^2 for the effective mass of the
    /// pair at the point (their masses and inertias along the normal). What a perfectly
    /// inelastic impact would turn into heat, dents and debris.
    f64 energy = 0.0;
};

} // namespace plato::physics
