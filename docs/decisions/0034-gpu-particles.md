# 0034: Particles on the GPU

- **Status:** accepted
- **Date:** 2026-12-22

## Context

Phase 6.2 asks for 10⁵ to 10⁶ particles in Vulkan compute (rings, debris disks, galaxy
collisions), drawn straight from the GPU's buffers.

Every particle pulling every other is out of reach at that size: 10⁶ particles make 10¹²
pairs a step, some 3 s of the development machine's GPU (RTX 2080 Ti). The CPU's tree (ADR
0033) takes tens of milliseconds for 10⁴ bodies.

## Decisions

1. **Some particles pull, the rest are tracers.** A halo's particles pull every particle,
   themselves included. A disk's are pulled and pull nothing.
   - **A step costs particles × pulling ones,** worked out pair by pair, so it is exact but
     for rounding. A galaxy's mass needs thousands of samples; its looks need hundreds of
     thousands.
   - **What it leaves out:** a disk's own gravity, so no spiral arms or bars that a disk
     makes by itself. Tides, bridges, tails and wakes are all there.
   - **A tree on the GPU** would lift that. It is much more machinery, and nothing planned
     needs it yet.
2. **`plato.ParticleSystem` is data** (`plato/sim/particles.hpp`): clouds, each a Plummer
   halo, a disk on circular orbits, or both. `plato::sim` makes the particles and decides
   which steps are due, with no GPU, so that part is tested everywhere.
3. **The world's bodies pull the particles and are not pulled back.**
   - **On a body of an N-body system,** the particles are measured from that body and fall
     with it. What they feel from the others is the tide, so a ring follows its planet.
   - **On any other entity,** they are in its coordinates, and its own `GravitySource` and
     its children's pull them.
   - **At most 32 bodies,** the strongest.
4. **Steps have their own fixed length,** apart from the ticks. Time warp then changes how
   many are taken, not what they do.
   - **Bodies are placed at each step's own time,** by the cubic through their places and
     velocities at the ticks on either side.
   - **A picture takes only the steps it has reached.** It is of a time up to one tick ago,
     and under warp a tick can hold 64 steps.
   - **Between steps, x + vτ + ½aτ²:** what leapfrog's own next step does, so the motion on
     the screen has no joints.
5. **A module of its own, `plato::particles`,** submits to the graphics queue apart from the
   renderer's frames, so particles go on while the window is minimized. At most three
   submissions are under way; past that it waits. None holds more than 2 × 10¹⁰ pairs, so
   Windows does not take the GPU for hung.
6. **Single precision, in units that suit it.**
   - **A length is a power of two near the cloud's size, and a time is one step.** In
     metres and seconds a galaxy's r² overflows a float.
   - **Places are kept in two floats,** the second the first's rounding error. A particle
     10⁸ m out, moving 1 cm a step, is 0.5 mm off after 20,000 steps; a float alone cannot
     hold such a step at all.
   - **That sum is compiled with `-fp-mode precise`,** in a file of its own. The `precise`
     keyword alone puts nothing in the SPIR-V (slangc 2026.17).
   - **The camera's place is split the same way,** so particles near it do not jitter.
7. **They are drawn as added point sprites,** after the meshes and tested against their
   depth. The vertex shader reads the solver's buffers; nothing is copied.
8. **Time warp is held to what the GPU can do in a tick** (`particle_warp_limit()`), counted
   from the work and never from measured time (ADR 0024). Moving a particle counts as 200
   pairs: without that, a million-particle ring at extreme warp ran at 4 frames a second.

## Measured

On an RTX 2080 Ti, Release:

| Scene | Particles | Pulling | A step | Drawing |
|---|---|---|---|---|
| `galaxy_collision` | 136,384 | 16,384 | 4.2–8.4 ms | 0.2 ms |
| the same, larger | 1,000,000 | 4,096 | 12.4 ms | 1.6 ms |
| `planet_rings` | 1,000,000 | 2 bodies | 0.55 ms | 0.6 ms |

That is 3 to 5 × 10¹¹ pairs a second where pulls are most of the work. Both shipped scenes
run at 60 frames a second.

Against the CPU's direct sum in double precision:

- **Pulls** differ by 3 × 10⁻⁷ (rms, relative), in a cloud of 1 m, 10⁸ m or 5 × 10²⁰ m.
- **150 steps** end 5 × 10⁻⁷ away.
- **A halo of 2,000** keeps its energy to 7 × 10⁻⁶ over 1,000 steps.

## Consequences

- **Particles are for looking at.** They are not saved and not in the state hash, and they
  start afresh when a world is loaded.
- **The same run gives the same bits on the same GPU and driver only.** Nothing that must be
  reproducible may depend on them.
- **`simrun` does not move them,** and says so.
- **Editing the two step shaders needs a restart;** `particles.slang` reloads like the rest.
- **`rhi::ComputePipeline`** is there for later compute work. It takes buffers by address
  only, no descriptors.
