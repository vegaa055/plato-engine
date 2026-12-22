# 0032: Bodies across frames

- **Status:** accepted
- **Date:** 2026-12-21

## Context

Milestone 5 is: fly a Newtonian ship around a voxel asteroid that is itself in orbit,
collide with it, dig into it, and dock with a station. Phases 5.1 to 5.6 gave each piece,
but two gaps stopped them making one flight:

- **A rigid body stayed in its frame** (ADR 0026, ADR 0030). The shuttle could fly out of
  the rigid body lab, but it went on in the lab's space for ever. It never reached the
  planet's frame, where the moonlet orbits.
- **The camera following a craft stayed in the frame it started following in.**

The camera, by itself, already went from frame to frame (ADR 0019): `FrameTree::locate()`
says which frame a point belongs to, by the frames' extents.

## Decisions

1. **After each step, physics moves each dynamic body into the frame it now belongs to.**
   - **Which frame:** `Frames::locate()` from its position. A frame it is beyond 1.1
     extents of lets it go, and a child it comes within the extent of takes it.
   - **How:**
     - It becomes a child of that frame.
     - Its position, rotation, velocity and angular velocity are re-expressed there: in a
       turning frame, less the turning at it.
     - Its two world transforms, latest and previous, go through the same change, so it is
       drawn going on from where it was.
   - **It is made again in the new frame's space** next tick. Its craft keeps its fuel
     and status.
   - **`sim::move_into_frame()` and `sim::change_frame()`** do the move, for any entity.
     The rails used `change_frame()` already, privately.

2. **Some bodies stay in their frame:**
   - **Bodies joined together go together, or not at all:** only when every one of them
     belongs in the same new frame.
   - **A body held to its frame by a joint stays.**
   - **A body with a `plato.RailSwitch` stays** (ADR 0030). Its coast or orbit is its
     frame's, so it must go back on its rails there.
   - **No body goes into a frame carried round by a turning one.** Physics cannot simulate
     there (ADR 0029).

3. **A camera that follows a craft follows it into each frame.** Its offset from the craft,
   and the way it looks, are turned into the new frame's axes.

4. **Two sandbox aids:**
   - **`--pilot NAME`** flies a craft from the start, with the camera following it.
   - **`--voxel-stress`** now carves and builds on the voxel body nearest the camera, not
     the first one.

The mouse already carved and built on any voxel body: the cursor's ray goes into every one.

## What it gives

- **Tests (`tests/physics/test_crossing.cpp`, 6 cases):**
  - **Leaving a frame:** a probe at 10 m/s leaves a 50 m lab 55 m out and goes on in the
    world, at the same place (to 1e-6 m) and velocity. Its drawn motion does not jump.
  - **Into a moving frame:** a probe at 20 m/s overtakes a frame moving at 5 m/s, and joins
    it at 15 m/s, where it was.
  - **Into a turning frame:** the crossing moves it nothing (1e-6 m). In the frame it feels
    Coriolis and centrifugal forces, and flies straight to 6.4 cm over 3.8 s. That is the
    integrator's own error in a turning frame, as in `test_gravity.cpp`.
  - **Joined bodies:** two welded crates cross together, and are welded again in the world.
    A kite on a line to its lab stays in the lab.
  - **A craft keeps its fuel.**
  - **Rails:** a courier off its rails stays in its lab.
  - **Turning frames:** a body never goes into a frame a turning one carries round.
- **In the sandbox:**
  - **The flight:** launched from the rigid body lab at 200 m/s, the shuttle passes
    through the star cluster into the planet's frame in 4.6 s. The camera follows it into
    each.
  - **The moonlet:** as the shuttle comes within 250 m, the moonlet leaves its rails. The
    voxel cursor finds it, and carves and builds on it.
  - **Debris:** bodies knocked out of the lab go on in the world.
- **Milestone 5:**
  - Every part of it is in one world: a ship flown by hand, a voxel moonlet in orbit that
    it can hit and dig into, and a station to dock with.
  - The station is in the rigid body lab. The moonlet is 2 km away, round the planet.

## Known limits

- **A body is moved after the step it crossed in.** For one tick, it is simulated in the
  frame it is leaving. That is harmless, because a frame's extent is far from anything in it.
- **Joined bodies that would go to different frames** all stay, until they agree.
- **A body with a rail switch never leaves its frame** (ADR 0030 still holds for it).
- **Each crossing makes the body again,** with Jolt's contact cache and sleep state reset.

## Left for later

- Rails that move a body into the sphere of influence it enters.
- Moving joined groups that span a frame's boundary, so a long tether can cross.
