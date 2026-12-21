# 0026: The Jolt bridge

- **Status:** accepted
- **Date:** 2026-12-21

## Context

Phase 5.1 asks for:
- Jolt Physics built with `JPH_DOUBLE_PRECISION`.
- `RigidBodyDef` and `ColliderDef` assets.
- Rigid-body components kept in step with Jolt's bodies.
- Jolt running its work on the engine's job system.

Milestone 5 then needs these bodies to live in the gravity field (5.2), fly as ships
(5.3), hit voxel asteroids (5.4), and dock (5.6).

The engine already has:
- Double positions, in reference frames (ADR 0019).
- A fixed tick that grows longer under time warp but never takes larger steps (ADR 0024).
- Determinism checked bit for bit (ADR 0025).

Jolt keeps positions in double when asked. Velocities, rotations and inertia stay single
precision. Its defaults are made for games on a planet's surface: linear damping of 0.05,
a top speed of 500 m/s, and no gyroscopic forces.

## Decisions

1. **Jolt v5.7.0, fetched and built with the engine** (`cmake/PlatoDependencies.cmake`).
   - `DOUBLE_PRECISION` and `CROSS_PLATFORM_DETERMINISTIC` are on. Object streams,
     install rules, shared libraries, GPU compute, and the debug renderer and profiler in
     release builds are all off.
   - **Jolt is linked privately, and no public header includes it.** Jolt's CMake gives
     whatever links it its `JPH_*` defines and `-m` flags. Kept inside `plato::physics`,
     those defines cannot differ between two files that both see Jolt's types. That
     mismatch is the ODR trap ARCHITECTURE §7 warns of.
   - **On MinGW, Jolt keeps to SSE4.2:** AVX, AVX2 and F16C are off.
     - GCC there cannot align the stack for 256-bit values, and double precision's vectors
       are 256-bit with AVX. The first body made crashed on an unaligned `vmovdqa`.
     - F16C is off too, because GCC's `-mf16c` turns AVX back on.
     - MSVC, and GCC and Clang on Linux, keep Jolt's defaults.
2. **Definitions are assets** (`plato/physics/bodies.hpp`).
   - **`plato.ColliderDef`:** one or more spheres, boxes, capsules and cylinders. Each can
     be placed and turned in the body's axes and given its own density.
   - **`plato.RigidBodyDef`:** the motion (dynamic, kinematic or static) and the collider.
     Then a density, or a mass that overrides it (the inertia is scaled to match), and
     friction and restitution. Then damping, the top speed and spin, gyroscopic forces,
     sleeping, and continuous collision for fast bodies.
   - **The defaults are for space:** no damping, 10 km/s, and gyroscopic forces on, so a
     free body tumbles as it should.
   - **`plato.RigidBody`** names a definition and holds the centre of mass's velocity and
     angular velocity, in the frame's axes. Writing them pushes the body. Reading them
     shows how it moves.
   - The body's `plato.Transform` is the body's own origin, not its centre of mass. Its
     scale scales the collider.
3. **One Jolt space for each reference frame that holds bodies.**
   - A body's parent must be a `plato.ReferenceFrame`. A body with no parent goes in the
     world's space.
   - A space works in its frame's coordinates, so its positions stay small wherever the
     frame is.
   - For now each frame is taken to be at rest, with no gravity: Jolt's own gravity is
     zero. Phase 5.2 adds the field and the forces from the frame's own motion.
   - Bodies in different spaces do not touch.
4. **One system, "Rigid bodies", runs alone in the Sim phase, on the calling thread.**
   Each tick it does four things:
   - **Sync in, in entity order, so a run is the same every time.**
     - A body is removed when its entity or its components are gone.
     - A body is made again when its frame, scale, definition or collider changes. Asset
       reloads count.
     - Otherwise a moved `plato.Transform` (a teleport) or a new velocity is passed to
       Jolt. Such a change is found by comparing with what the system last wrote.
   - **Step:** a long tick is taken as several normal ones, never as one larger one
     (ADR 0024).
   - **Sync out:** each moving body's position, rotation (normalised in double) and
     velocities are written back.
   - **`PhysicsWorld::sync`** does only the first part, for reading masses and totals
     before the first step.
5. **Jolt's jobs run on `plato::JobSystem`** (`JoltJobs`, over Jolt's
   `JobSystemWithBarrier`).
   - Each job is submitted at high priority as soon as it can run. Jolt's waits help run
     jobs.
   - With no job system, Jolt's single-threaded one is used.
   - The working memory for a step is set aside once: 16 MB, falling back to the heap.
     The limits follow Jolt's own sizing: 65,536 bodies and 10,240 contacts a space.
   - **This found a race in `JobSystem::submit`.**
     - A task was recorded as in flight before enki queued it. Until then it counted as
       complete, so another thread's `submit` could drop it.
     - A caller that also dropped the handle, as the adapter does, then freed a queued
       task.
     - Nothing before had submitted from several threads at once. Tasks are now queued
       first. A core test submits trees of jobs from four workers: it crashed every time
       before the fix, and passes now.
6. **What cannot be simulated is left alone, and the reason is named.**
   - These bodies are refused:
     - A body that gravity, a coast or an orbit also moves. There is one mover at a time.
     - A body whose parent is not a frame.
     - A body whose definition or collider does not resolve or is not valid.
     - A body that does not fit in its space.
   - Each reason is logged when it changes and can be read back (`PhysicsWorld::refusal`).
     The body is simulated as soon as it is put right.
7. **Awake bodies hold time warp back** (`physics_warp_limit`).
   - A tick may take up to `work_per_tick` (20,000) body-steps.
   - With 27 awake bodies, a tick can be up to 740 normal ones long.
   - Sleeping bodies cost nothing.
8. **`PhysicsWorld` reports what it holds.**
   - Counts of spaces, bodies, awake bodies and last tick's steps.
   - A body's mass, centre of mass and inertia.
   - A frame's total momentum, angular momentum about its origin, and kinetic energy.

## Consequences

- **Tests** (`tests/physics/test_physics.cpp`), checked against mechanics:
  - **A free body:** coasts and spins as set, 10⁹ m from the origin, to 3 µm after a second.
  - **Two equal balls meeting head on, elastically:** they swap velocities, and the
    kinetic energy is unchanged to every printed digit.
  - **A pile-up of 27 crates flung together:** momentum is kept to 1e-6, and angular
    momentum to 0.2%.
  - **The tennis-racket flip:** a 1×2×3 m slab spun about its middle axis flips 3 times in
    30 s, with angular momentum kept within 1.2%. Without gyroscopic forces it never
    flips: that is how Jolt's defaults would have moved it.
  - **Determinism:** the same bits twice, with 3 worker threads, and in ticks 6 and 30
    times as long.
  - **Changes from outside:** teleports, pushes, removal, moving a body to another
    frame, scale changes and reloaded definitions.
  - **Other motions:** static and kinematic bodies.
  - **Mass:** from densities and from an override, a cube's inertia, and a hammer's
    centre of mass.
  - **Refusals, and the warp limit.**
- **In the sandbox:**
  - A "rigid body lab" frame holds a wall of crates, a cannonball that breaks through it,
    and a slab that tumbles over (`--camera-frame "rigid body lab"`).
  - The stats panel's Rigid bodies section shows the counts and each space's momentum and
    energy.
- **Known limits:**
  - Rotations and velocities pass through single precision on every tick. A velocity
    written in double is read back rounded to float.
  - Frames are taken to be at rest, and nothing pulls bodies yet (5.2).
  - Changing a body's scale makes it again, which costs more than moving it.
  - The angular-momentum checks need loose bounds, at 0.2% and 1.2%: Jolt keeps inertia
    and spin in float, and its gyroscopic term is explicit.
- **Left for later:**
  - Gravity on bodies, and forces from moving frames (5.2).
  - Contact events (5.4).
  - Constraints (5.6).
  - Running rigid bodies in `simrun` and `sim::ScenarioRun`. Both build their own
    schedules, so they need a hook to add the physics systems.
