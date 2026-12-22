# 0030: On rails and off

- **Status:** accepted
- **Date:** 2026-12-21

## Context

Phase 5.5 asks for:
- Distant bodies that move analytically.
- Promotion to full simulation near the action.
- Demotion again, without losing their state.

Two movers already exist:
- **Rails (ADR 0023):** a `plato.Orbit` is a fixed Keplerian orbit and a `plato.Coast` a
  patched-conic free fall. Both are exact and cost almost nothing, but nothing touches them.
- **Physics (ADRs 0026–0029):** rigid bodies feel gravity, fire thrusters and collide. It
  costs a Jolt body each, and is only as exact as its integrator.

Until now physics refused a body that had both ("one mover at a time").

## Decisions

1. **A `plato.RailSwitch` lets a body have both, one at a time.**
   - **What it needs:** a body with a `plato.RigidBody`, rails (an Orbit or a Coast) and a
     `plato.RailSwitch`.
   - **When it switches:**
     - It leaves its rails when it is nearer than `promote` to a `plato.Focus`.
     - It goes back on them when it is farther than `demote` from every focus.
     - Between the two it stays as it is, so it does not flicker at the edge.
   - **Its state:** `off_rails` says which mover it has now, and is saved with the world.
   - **Defaults:** promote 1000 m, demote 1500 m.
   - **A focus is any entity with a `plato.Focus` and a Transform,** in any frame. Its
     distances are measured through the frames (`sim::Frames::point`), so they are exact
     between nearby frames.
   - **A focus's `reach` scales every switch's distances,** for that focus.
   - **Why entities, not the camera:**
     - A headless server has no camera.
     - Several players need several foci.
     - The sandbox makes both its camera (a "camera viewpoint" entity it moves, never
       saved) and the shuttle foci.

2. **The switch happens at the end of a tick: PostSim "Rail switch".**
   - **It runs alone.** At that point a body on rails stands where its rails put it, and
     one off rails where physics did, at the same time.
   - **Promoted:**
     - The `RigidBody`'s velocity becomes the rails': the Coast's, or the Orbit's at this
       time (`state_of`).
     - Physics makes the body from its Transform the next tick.
   - **Demoted, onto a Coast:**
     - The Coast's velocity becomes the body's.
     - Its path is worked out again, because the Coast's run sees its state change.
   - **Demoted, onto an Orbit:**
     - Its elements are worked out from its position and velocity (`elements_of`).
     - Their epoch is this time.
   - **Its position is its Transform's either way,** so nothing jumps.
   - **Its turning goes on:**
     - On rails, the body turns at its `RigidBody`'s angular velocity, which stays as it
       was.
     - Off rails, physics turns it.

3. **Each mover leaves the other's bodies alone.**
   - **Physics refuses a body on its rails,** quietly (at DEBUG): "it is on its rails".
   - **"Orbits", "Coast" and `place_on_rails` skip a body off its rails** (`sim::off_rails`).
   - **A switch on a body that also has `plato.GravityAffected` is refused:** n-body gravity
     would be a third mover.
   - **So is a switch on a body with no rails.** It would have nothing to go back on.

4. **A body physics will not take goes back on its rails.**
   - **A real refusal** (a bad definition, say):
     - The body is demoted.
     - It is held on its rails (`RailStats::held`), so the refusal is not tried every
       tick.
     - The refusal is named in the log.
   - **A wait is not a refusal.** For example, a voxel body's voxels are generated
     during its first tick (`PhysicsWorld::waiting`).
     - Until then the body stays on its rails, so it keeps moving.
     - It is promoted again the next tick.

5. **`physics::RailStats` counts the switches.**
   - **What it counts:** bodies on rails and off them, promotions, demotions, and the
     bodies held.
   - **The sandbox's stats panel shows it,** under Rigid bodies.

## What it gives

- **Tests (`tests/physics/test_rails.cpp`, 6 cases):**
  - **Promotion and demotion:** on rails far away, a rigid body near, both distances
    respected in between, and the velocity carried both ways.
  - **A circular orbit, 1000 m about a planet,** measured after a minute against the exact
    orbit:

    | Off rails for | Error after a minute |
    |---|---|
    | Never | 7 × 10⁻¹¹ m |
    | One tick | 2.8 × 10⁻⁴ m (the one physics step's own error) |
    | Ten seconds | 0.15 m, with the radius within 4 × 10⁻⁵ |

  - **An orbit pushed by 5 m/s while off rails** goes back on the orbit vis-viva gives
    (a to 10⁻⁹), and moves on from where it was without a jump.
  - **Turning on rails:** 0.5 rad/s for 2 s is 1 rad exactly.
  - **A body physics refuses** is held on its rails, still coasting.
  - **Checks:** the distances, the reach, and a switch with no rails.
- **In the sandbox:**
  - **New:**
    - A voxel moonlet orbits the planet (a = 150 m), turning slowly.
    - The relay (an Orbit) and the courier (a Coast) are rigid bodies too.
    - All three have switches: promote 250 m, demote 350 m.
    - The camera and the shuttle are foci.
  - **A 70 s run with a fixed focus beside the moonlet's orbit:**
    - The moonlet left its rails, went back on them at 20 s and left them again at 54 s.
    - The relay went off and on twice, and the courier once.
  - **With the planet's moon taken out:**
    - The moonlet went back on its rails at a = 149.998 m and e = 0.0791. It started at
      a = 150 m and e = 0.08.
    - That is the integrator's own wobble: about ωdt/2 in eccentricity, at 60 Hz.
  - **With the moon:**
    - The moonlet went back on its rails at a = 152.8 m.
    - Physics felt the moon pull it, which its rails do not. The orbit it was put back on
      keeps what the moon did.

## Known limits

- **The two movers model different worlds.**
  - Rails are two-body: a body and its parent only.
  - Physics feels every gravity source in the frame.
  - A body's orbit is changed by its visits, as the moonlet's was by the moon.
- **Physics is less exact than rails.**
  - Jolt's symplectic Euler at the tick rate leaves about ωdt/2 in eccentricity per visit.
  - Jolt keeps velocities in single precision: about 10⁻⁷ of the speed per hand-over.
- **Off rails, a body stays in its frame.**
  - Physics moves other bodies between frames (ADR 0032), but not one with a switch.
  - A coasting body that would cross into another sphere of influence while off rails
    stays in the frame it was in.
- **Every tick, each switch is measured against each focus.** That is fine for dozens,
  but not for thousands.
- **A body that waits** (its voxels) is counted as promoted twice.
- **Off rails, a coast's drawn path is the one it had when it left its rails.**

## Left for later

- Switches for n-body bodies (`plato.GravityAffected`).
- A spatial index of bodies and foci, for many of each.
- Moving a body between frames while it is off rails.
- Demoting docked and joined bodies together (Phase 5.6).
