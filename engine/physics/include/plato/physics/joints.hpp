// Joints and docking (ADR 0031): bodies held together.
//
// A joint is an entity of its own with a plato.Joint, anywhere in the world (its
// Transform, if it has one, means nothing). It names two rigid bodies by their plato.Key
// (ecs/key.hpp), or one and the frame they are in:
//
//   { "name": "hatch hinge", "components": { "plato.Joint": {
//       "a": "hatch", "b": "station", "kind": "hinge",
//       "anchor_a": [0, 1, 0], "axis": [1, 0, 0], "min_angle": 0, "max_angle": 1.6 } } }
//
// Kinds:
//   fixed     holds b where it is on a: docking, and the parts of a ship
//   hinge     turns about `axis` (in a's axes) through anchor_a, between the angles
//   point     a ball joint at anchor_a
//   distance  keeps anchor_a and anchor_b between min_length and max_length apart: a
//             tether, slack inside it; with a stiffness, an elastic one
//
// Its pose: the first time physics makes a joint, it records where b is on a (`placed`,
// `b_position`, `b_rotation`), and saves it. Every time it is made again (after a load,
// or when a body is remade) it holds the bodies to that pose, so a hinge's angles and a
// dock's fit are kept. A world file may give the pose itself, `placed` true.
//
// Both bodies must be in the same frame's space, and a dynamic body one of them. Joined
// bodies do not collide with each other unless `collide` is set. A joint with a break
// force or torque breaks when the force it carries in a step goes over it: it is then
// `broken`, saved, never simulated again, and a JointBroken event is sent.
//
// A craft (craft.hpp) counts the dynamic bodies fixed to it, directly or through others,
// as carried: its flight assist moves them with it, and its delta-v is theirs too.
//
// Docking: a rigid body with a plato.DockingPort docks with another port in its frame
// when the two come within `range`, face each other within `angle` and close slower than
// `speed`. "Docking" (PostSim) then makes a fixed joint between them, a child of their
// frame, and sends a Docking event. Setting a port's `undock` parts them: the joint is
// removed and they are pushed apart at `push`. A port docks again only once it has been
// more than twice its range from the other.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/ecs/world.hpp>

#include <numbers>
#include <string>

namespace plato::physics {

/// plato.Joint: holds two bodies together.
struct Joint {
    std::string a;              ///< the plato.Key of one body
    std::string b;              ///< the other's; empty: the frame a is in
    std::string kind = "fixed"; ///< fixed, hinge, point or distance
    dvec3 anchor_a{0.0};        ///< m, on a, in its axes from its origin (unscaled)
    dvec3 anchor_b{0.0};        ///< m, on b, in its axes (distance only)
    dvec3 axis{0.0, 1.0, 0.0};  ///< hinge: in a's axes
    /// Hinge: rad, from the pose it was made at; both pi (the default) is free.
    f64 min_angle = -std::numbers::pi;
    f64 max_angle = std::numbers::pi;
    /// Distance, m. max_length 0: the distance between the anchors when first made.
    f64 min_length = 0.0;
    f64 max_length = 0.0;
    /// Distance and hinge limits: a spring instead of a hard stop, Hz (0: hard), with
    /// this damping ratio.
    f64 stiffness = 0.0;
    f64 damping = 0.0;
    bool collide = false;   ///< whether the two bodies still collide with each other
    f64 break_force = 0.0;  ///< N; 0: never breaks
    f64 break_torque = 0.0; ///< N m; 0: never breaks
    bool broken = false;    ///< it broke (or was broken): never simulated
    // Where b sits on a: recorded by physics the first time the joint is made.
    bool placed = false;
    dvec3 b_position{0.0};                ///< b's origin, in a's axes from a's origin
    dquat b_rotation{1.0, 0.0, 0.0, 0.0}; ///< b's rotation, in a's

    /// A known kind; finite values; a non-zero axis; min <= max for the angles (within
    /// +-pi) and the lengths (0 or more); forces, stiffness and damping 0 or more; a not
    /// empty and not b.
    [[nodiscard]] Result<> validate() const;
    bool operator==(const Joint&) const = default;
};

/// plato.DockingPort: where a rigid body docks, and what it is doing.
struct DockingPort {
    dvec3 position{0.0};            ///< m, in the body's axes from its origin (unscaled)
    dvec3 direction{0.0, 0.0, 1.0}; ///< outward, in the body's axes
    f64 range = 0.5;                ///< m: how near the other port must come
    f64 angle = 0.2;                ///< rad: how far off facing it may be
    f64 speed = 0.5;                ///< m/s: the fastest closing it takes
    f64 push = 0.2;                 ///< m/s: how fast undocking parts the two
    f64 strength = 0.0;             ///< N: its joint's break force (0: never)
    bool undock = false;            ///< set to part it from what it is docked to
    // Its state (saved).
    std::string joint; ///< the plato.Key of its docking joint; empty: free
    bool armed = true; ///< false until it has moved away after undocking

    /// Finite; a non-zero direction; range, angle (below pi) and speed above 0; push and
    /// strength 0 or more.
    [[nodiscard]] Result<> validate() const;
};

/// A joint broke (ADR 0031): its force or torque went over what it takes.
struct JointBroken {
    ecs::Entity joint = ecs::null_entity;
    ecs::Entity a = ecs::null_entity;
    ecs::Entity b = ecs::null_entity; ///< null: the frame
    f64 force = 0.0;                  ///< N, in the step it broke
    f64 torque = 0.0;                 ///< N m
};

/// Two ports docked, or parted.
struct Docking {
    ecs::Entity a = ecs::null_entity; ///< the bodies, lower entity first
    ecs::Entity b = ecs::null_entity;
    ecs::Entity joint = ecs::null_entity; ///< null once parted
    bool docked = true;                   ///< false: they parted (undocked, or the joint went)
};

} // namespace plato::physics
