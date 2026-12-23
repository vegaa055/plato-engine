// A patch of ground as a Jolt mesh (ADR 0039). Private: only physics_world.cpp uses it.
#pragma once

#include <plato/core/result.hpp>
#include <plato/terrain/ground.hpp>

// clang-format off
#include <Jolt/Jolt.h> // first: the other Jolt headers need what it sets up
// clang-format on

#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Collision/Shape/SubShapeID.h>

namespace plato::physics::detail {

struct GroundShape {
    JPH::RefConst<JPH::Shape> shape;
    dvec3 origin{0.0}; ///< from the planet's centre, m
};

[[nodiscard]] Result<GroundShape> make_ground_shape(const terrain::Surface& surface,
                                                    const terrain::PatchKey& key, JobSystem* jobs);

/// Whether a triangle of a make_ground_shape is of its rim: the neighbour's, there only so
/// that Jolt knows how the ground bends across the patch's edge. Nothing touches it.
[[nodiscard]] bool on_rim(const JPH::Shape& shape, const JPH::SubShapeID& triangle);

} // namespace plato::physics::detail
