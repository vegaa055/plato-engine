# 0027: Gravity on rigid bodies

- **Status:** accepted
- **Date:** 2026-12-21

## Context

Phase 5.2 asks for:
- Jolt's gravity set to zero.
- Forces on each body from the `sim` gravity field.
- A tidal approximation inside local "physics bubbles".

Since Phase 5.1, each reference frame that holds rigid bodies has a Jolt space of its own,
in the frame's coordinates (ADR 0026). Gravity was zero, and a frame was taken to be at
rest.

Frames move in several ways:
- On rails about a body (ADR 0023).
- At a set velocity.
- Turning, as a body's surface frame does.

Sources pull from many places:
- Bodies on rails.
- N-body systems (ADR 0021).
- Point masses held still.

Positions far from a frame cannot be compared in one global origin, so whatever a space
feels must be worked out relative to its frame (ADR 0019).

## Decisions

1. **Each space is a bubble that falls freely with its frame.**
   - **The bubble's frame** is the space's own frame, or the frame it sits at the origin of,
     as far up as that goes. A body's turning surface frame sits at the body's origin, so
     a space on the surface is in the body's bubble.
   - **The world's own space is inertial,** and is not a bubble.
   - **A space whose bubble is carried round by a turning frame, away from that frame's
     origin, is refused.** Such a frame is held in place, not falling, and the rule below
     would be wrong for it.
   - A frame moved at a set velocity is taken to fall freely too. A frame on rails or in
     an N-body system does fall freely, as near as its model allows.
2. **Sources inside the bubble pull in full; every other source acts as a tide.**
   - **Inside** means the bubble's own entity, or any source with the bubble's frame
     somewhere above it: the body the frame is, and moons, rocks and stations within it.
     In the world's space, every source is inside.
   - Each source inside pulls as a point mass. **Within its `radius` it pulls as a uniform
     sphere** (gm x / R³), so nothing blows up at the centre.
   - **Outside, a source pulls the bodies and the frame's origin alike, apart from the
     difference.** That difference is taken to first order, as the source's tidal tensor
     at the origin:
     - `gm / r³ (3 r̂ r̂ᵀ − I)`, summed over the outside sources once a tick.
     - A body at `x` then feels `T x`.
     - The error is of second order in `|x| / r`.
3. **A turning frame adds the centrifugal and Coriolis terms.**
   - The frame's spin is taken relative to the world's axes, through every frame above it.
   - **The Coriolis term is taken at the step's mean velocity** (a Cayley step), so it turns
     a body's velocity without growing it. Taken at the start of each step, as an
     ordinary force, it fed energy in: a body let go in a turning frame was four times as
     far off after 5 s, and its error kept growing.
4. **Applied as forces, before each Jolt step, on awake dynamic bodies only.**
   - The force is the body's mass times its acceleration, at its centre of mass.
   - Sleeping bodies are not woken, so crates at rest on a small world stay asleep.
   - The sources are found once a tick, after "Orbits", "Coast" and "Gravity" have moved
     them, from a fresh snapshot of the frames (`sim::Frames::now`). Previously
     `Frames::build` read last tick's world transforms.
   - They are summed in entity order, so runs repeat bit for bit.
5. **What else changes:**
   - **A rigid body that is itself a gravity source is refused.** Bodies do not pull yet.
   - **`PhysicsWorld::gravity_of`** gives the acceleration a body felt in its latest awake
     step.

## Consequences

- **Tests** (`tests/physics/test_gravity.cpp`), each checked against an exact answer:
  - **A Kepler orbit, 60 steps a radian:**
    - Energy is kept to 3e-4.
    - The radius swings between 99.18 and 100.85 m. That is Jolt's first-order integrator
      (symplectic Euler), about n dt / 2.
    - After one period the probe is back within 0.11 m of its start.
  - **Inside a uniform sphere:** a probe swings harmonically, within 0.19 m of
    `25 cos ωt` over 10 s.
  - **Tides in a station falling round a planet:** checked against two exact Kepler
    orbits.
    - Let go 5 m out, the probe drifts 2.2 m in 3 s, and is off by 4.7% of that.
    - Let go 2.5 m out, it is off by 2.6%. Half the distance gives half the relative
      error, which shows the error is of second order.
  - **Seen from a turning frame:** a probe at rest in the world goes round. After 26 m it
    is 0.10 m from the exact path.
  - **A synchronous orbit above a moon's turning surface stays put** over a whole turn.
    This checks the bubble rule, the centrifugal and Coriolis terms, and the moon's full
    pull together.
  - **Crates let go above a small world** land, settle, and fall asleep, and gravity does
    not wake them.
  - **Determinism:** with a far sun's tide and collisions, results are the same bit for
    bit with jobs and in long ticks.
  - **Refusals:** a frame carried round by a turning one, and a rigid body that pulls.
- **In the sandbox:**
  - The planet has a solid surface (a static sphere at its radius).
  - Six 3 m crates go round it on tilted orbits, with trails.
  - Two crates let go above it land and rest on the surface.
  - After 30 s the debris' orbital energies are within 0.3% of circular orbits' (the moon
    perturbs them).
  - **The planet and its moon were drawn at half their size.** A shape's `size` is its
    full extent, so scale 30 drew a radius of 15 against a gravity radius of 30. Both
    models are now drawn at their physical radii.
- **Known limits:**
  - Jolt's integrator is first order. An orbit needs many steps a radian to keep its
    shape, though it keeps its energy.
  - The tide is first order in `|x| / r`, so a large bubble near a large body needs it
    to be small.
  - Sources inside the bubble are taken where they are at the end of the tick, for every
    step of a long tick. A moon racing round inside a bubble under high warp is felt a
    little late.
  - A frame held at a set velocity near a body is treated as falling, so its bodies do
    not fall towards the body.
  - There is no gravity-gradient torque: a long body does not settle along the field.
- **Left for later:**
  - Rigid bodies that pull (5.4, for asteroids that are bodies).
  - Ships' own forces (5.3).
  - Promoting and demoting between rails and bubbles (5.5).
