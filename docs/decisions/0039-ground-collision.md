# 0039: Solid ground: collision patches made under each body, in the tick

- **Status:** accepted
- **Date:** 2026-12-22

## Context

Terrain (ADR 0035) was only drawn: craft flew through it. A planet's surface at the detail it is
drawn with up close is some 10^12 triangles, so it cannot be one collider. The patches that are
drawn cannot be used either: they depend on the camera and arrive when a worker thread finishes,
and a simulation must come out the same with any camera, or none, on any number of threads.

## Decisions

1. **`plato.GroundCollider` makes a terrain solid.** The ground stands in its entity's reference
   frame, where Jolt's space for that frame is. On a turning planet, ground and landed bodies
   are both at rest there, and stay asleep.
2. **Only the ground under bodies exists,** as static meshes: the terrain's own patches at its
   finest level, near each dynamic body and along its path. Which ones follows from the bodies'
   places and speeds alone.
3. **They are made in the tick that needs them, never "when ready".** The work is shared among
   threads and the results are added in a fixed order, so a run is the same bit for bit. The price
   is that a tick can wait for ground.
4. **A body far from the ground costs almost nothing.** The terrain's definition bounds how much
   the surface can rise over a distance, which gives a sphere the body cannot meet ground in.
   Nothing is looked up until it leaves that sphere.
5. **Seams do not bump.** A body rolling over the side of a mesh would hit the edges of its
   triangles from within. Each patch therefore also has the row of triangles beyond its sides,
   which Jolt uses to see that an edge is not a corner and which nothing can touch. Without that
   row a ball rolling at 21 m/s was thrown 6.5 m up.
6. **Nothing falls through.** Near the ground every body is swept through its step. One found
   wholly below it (put there by a scene or an edit) is set back on it, with a warning.
7. **Rails give way to ground.** A body with `plato.RailSwitch` becomes a rigid body before it
   comes within 1 km of the ground, wherever the foci are, and stays one below 1.5 km. Its path
   through the next tick is what is looked at, not its speed: at high time warp an orbit that only
   comes lower is not a landing.
8. **The sea is as hard as the ground.** It is part of the drawn surface, and there is no buoyancy.
9. **One surface for everyone.** `terrain::SurfaceLibrary` shares a loaded terrain between what
   draws it and what collides with it. An edited definition remakes both; one that does not
   load leaves the last good ground.
10. **In the sandbox:** `sandbox.OnGround` puts things at a latitude and longitude (only the
    terrain knows how high that is), `sandbox.AutoLand` lands a craft, and the stats panel has
    an altimeter. `landing.scenario.json` puts them together.
11. **`simrun` skips `plato.GroundCollider`,** by name: with no rigid bodies, ground changes
    nothing. It still refuses scenarios with rigid bodies, which it cannot simulate.

## Tested

- A crate dropped on hills comes to rest and sleeps, and no ground is made while it does. A ball
  stops within a couple of centimetres of the surface.
- A ball rolling across 142 patches never moves up or down faster than 0.34 m/s nor leaves the
  ground by more than 3.2 cm.
- Bodies thrown at the ground at 50, 500, 5,000 and 50,000 m/s all stop on it.
- The same landings match bit for bit on 1, 2 and 7 threads.
- A turning planet, the sea, ground that is not its own frame, edits, removal, voxel boulders, and
  the hand-over from rails at ticks of up to a minute.

## Measured

Release, 12 threads, on the shipped moon. A patch is 32 × 32 squares, and takes 5 ms on one
thread.

| | Ground, mean a tick | Worst tick |
|---|---|---|
| 500 crates dropped over 200 m × 200 m (464 patches) | 0.6 ms | 3.0 ms |
| One body at 30 m/s, 15 m up | 0.2 ms | 3.1 ms |
| One body at 300 m/s, 15 m up | 1.6 ms | 3.8 ms |
| One body at 1,700 m/s, 15 m up | 6.4 ms | 9.6 ms |

The first tick of the 500 crates makes all their ground at once: 330 ms. On a single thread a body
at 1,700 m/s near the ground takes 44 ms a tick, slower than real time.

## Consequences

- **Only bodies in the ground's own frame meet it.** Its frame's extent must reach well above its
  mountains, so that bodies are brought into it first (ADR 0032). Bodies with a `RailSwitch` do
  not change frames.
- **From far away the picture and the ground differ.** Up close they are the same surface to
  within the drawing grid (8 mm on an Earth). Distant ground is drawn coarser, so a distant
  body can seem to float or sink.
- **Very large bodies** (hundreds of metres across) are given at most 1,024 patches each.
- **A sudden jump in time warp** can carry a body on rails below the ground in the tick it
  happens. It is then set back on the surface, not crashed into it.
- **A planet that moves without being a reference frame** has its ground made again whenever it
  moves. Give such a planet a frame.
- **Terrain still casts no shadows,** so a mountain does not shade what stands behind it.
