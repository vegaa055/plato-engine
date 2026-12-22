# 0021: Direct N-body gravity

- **Status:** accepted
- **Date:** 2026-12-18

## Context

Phase 4.3 adds direct N-body gravity: every body pulls every other, O(N²), with
softening, a structure-of-arrays layout, SIMD and the job system.

It runs inside the integrators of ADR 0020, as their acceleration function, so it is
called several times a step (Yoshida4: three evaluations; Dormand–Prince: six).

It has to:
- be deterministic: the same bits on every run, whether or not there are jobs, and
  whatever SIMD the build has;
- scale to thousands of bodies;
- be data, as everything else in the world is.

## Decisions

1. **The kernel sums pulls from a structure of arrays** (`sim::GravitySources`,
   `sim::gravity_accelerations`).
   - **The arrays:** x, y, z and gm. They are padded to a multiple of four with sources
     of gm 0, so the kernel needs no tail loop.
   - **The targets:** positions in, accelerations out, one span each. That is the shape
     of the integrators' `AccelerationFn`.
2. **Four lanes, in one fixed order, whatever the instruction set.**
   - **The lanes:** lane k sums sources k, k + 4, k + 8, and so on. The lanes are then
     added as (0 + 1) + (2 + 3).
   - **The SIMD kernel:** SSE2, the x86-64 baseline, two doubles at a time, so two
     registers make the four lanes.
   - **The scalar kernel** does the same arithmetic in the same order, so the two agree
     bit for bit (tested). An AVX kernel would use the same four lanes and give the same
     bits, so a machine with it and one without would still agree.
   - **No fused multiply-add:** `plato_sim` builds with `-ffp-contract=off`, so a compiler
     never fuses a multiply and an add, which would round differently.
3. **Plummer softening, one length per system.**
   - **The formula:** a = Σ gm d / (|d|² + ε²)^(3/2). It is finite however close two
     bodies come, and the pull between two bodies is exactly equal and opposite, so
     momentum is kept.
   - **No self-force:** a source exactly at the target (|d|² + ε² = 0, the target itself
     with no softening) is masked to nothing.
   - **Why one length:** a softening per body would make the pull between two bodies
     unequal.
4. **Targets are split across jobs.**
   - **When:** at 64k pairs or more, at least 32 targets a job, via
     `JobSystem::parallel_for`.
   - **Why it is still deterministic:** each target's sum is the same whichever thread
     computes it, so jobs change the speed and nothing else (tested over a 300-body run).
   - **Below that:** one thread does all of it, because jobs would cost more than they
     save.
5. **Systems are entities** (`sim/nbody.hpp`).
   - **`plato.GravitySystem`** sits on a parent entity and holds an inline
     `IntegratorDef` (leapfrog by default) and the softening.
   - **The bodies** are the system's direct children, in the system's coordinates.
     - **`plato.GravitySource{gm}`:** the body pulls.
     - **`plato.GravityAffected{velocity}`:** the body is moved. The velocity lives here
       so the body has no other velocity for another system to integrate.
     - **Both:** a full member, such as a star in a cluster.
     - **A source alone:** held in place, such as a planet on rails until 4.5.
     - **Affected alone:** a test particle that feels but does not pull, such as a probe.
   - **Systems do not pull each other.** A system is the whole of what its bodies feel.
     Patched conics and spheres of influence (4.5) decide which system a body is in.
6. **"Gravity" (Sim) advances each system by the tick's dt.**
   - **Each tick:**
     1. It reads the bodies, since an editor or a teleport may have moved them.
     2. It advances them with the system's integrator.
     3. It writes their positions and velocities back.
   - **The run:** a derived `GravityRun` per system keeps the integrator (and so
     Dormand–Prince's step) and its arrays.
   - **Membership changes:** the run is rebuilt, and Dormand–Prince's step is reset.
   - **When a system stops:**
     - A bad integrator stops the system and says why (the stats panel shows it), until
       it is fixed.
     - So does a body whose state stops being finite.

## Measured

Release build on the development machine, 2048 × 2048 pairs (from the test, reported not checked):

| Kernel | Time | Pairs/s |
|---|---|---|
| scalar | 14.6 ms | 0.29 G |
| SSE2 | 7.1 ms | 0.59 G |
| SSE2, 4 threads | 2.0 ms | 2.1 G |

The sandbox's 512-star cluster (262k pairs a tick, leapfrog) takes 0.23 ms a tick.

## Consequences

- **Tests** (`tests/sim/test_gravity.cpp`):
  - **The kernel:** it matches the textbook sum to 1e-13. SIMD, scalar and jobs agree
    bit for bit. Softening gives the right pull and no self-force.
  - **A circular orbit** about a fixed source closes after a period to 8e-9 (Yoshida4,
    1,000 steps).
  - **A pulling pair** keeps its momentum (1e-13) and its centre of mass over 5,000
    steps.
  - **The figure-8,** as three entities, closes to 1e-6 after a period.
  - **Bodies join and leave;** a bad integrator stops its system until fixed.
  - **A 300-body run** ends bit for bit the same with and without jobs.
  - **World files:** systems load, validate and save.
- **The sandbox's star cluster.**
  - **What it is:** a Plummer sphere of 512 stars (scale radius 25 m, total gm 60, within
    three scale radii, at rest about its centre of mass). It is generated from a fixed
    seed by the scene script; every 16th star leaves a trail.
  - **The stats panel:** its Gravity section shows each system's integrator, bodies,
    steps and pairs, and the SIMD kernel in use.
  - **To get there:** `--camera-frame "star cluster"`.
- **The ship keeps its own semi-implicit Euler.**
  - ADR 0020 expected the ship to move through the sim module here. It does not:
    - it is in no gravity system, and nothing pulls it;
    - its controls write `sandbox.Velocity`;
    - the headless check measures exactly its Euler error.
  - **Later:** it joins a system when there are bodies to orbit (4.5) or becomes a Jolt
    body that feels the field (Phase 5, ARCHITECTURE §7).
- **Left for later:**
  - Barnes–Hut (since done: ADR 0033) or a fast multipole method, for N in the tens of thousands (at the rate
    above, O(N²) is about 48 ms an evaluation at 10k bodies on 4 threads).
  - AVX kernels, which would give the same bits.
  - Individual time steps per body.
