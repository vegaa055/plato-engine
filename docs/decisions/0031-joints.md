# 0031: Joints and docking

- **Status:** accepted
- **Date:** 2026-12-21

## Context

Phase 5.6 asks for:
- Docking, with fixed and hinge constraints.
- Tethers.
- Ships of several parts.

Rigid bodies (ADR 0026) move alone: nothing holds one to another. Jolt has constraints
between two bodies of one `PhysicsSystem`, which is one space (one frame) here. World files
cannot name another entity: an entity's `Name` is "not an identity", and the hierarchy is
written by nesting.

## Decisions

1. **`plato.Key` names an entity, so other data can refer to it.**
   - **It is a string, saved with the entity,** in `ecs` (`ecs/key.hpp`).
   - **Keys should be unique.** `find_key()` says when two entities share one, and a joint
     that names a shared key is refused.
   - **Why not entity ids:** they change from run to run, and a world file has none.
   - **Why not names:** two crates may both be called "crate".
   - **Why in `ecs`:** keys are not about physics. Scripts and quests will name things too.

2. **A joint is an entity of its own with a `plato.Joint`.**
   - **What it names:** body `a`, and body `b` or nothing (the frame they are in).
   - **Kinds:**

     | Kind | Holds |
     |---|---|
     | fixed | b where it is on a |
     | hinge | turning about an axis through a point, between two angles |
     | point | a ball joint |
     | distance | between two lengths: a tether, slack inside them, elastic with a stiffness |

   - **Why entities, not components on a body:** a body may have many joints, and a joint
     can be made, saved and removed by itself (docking does).
   - **Both bodies must be in one space, and one of them dynamic.**
   - **A joint waits, quietly, for a body that is not simulated yet.**
   - **Joined bodies do not collide with each other** unless `collide` is set (a tether's
     load does).
     - Each body's Jolt collision group is its entity.
     - One group filter holds the pairs to keep apart.

3. **A joint keeps the pose it was first made at.**
   - **The first time physics makes it,** it records where b sits on a (`placed`,
     `b_position`, `b_rotation`) and saves that.
   - **Every time it is made again** (after a load, or when a body is remade for a new
     definition), it holds the bodies to that pose, not to where they are found.
     - A dock's fit and a hinge's angles survive a save.
     - A body moved while the joint was gone is pulled back.
   - **A distance joint with no `max_length`** takes the distance when first made, and
     saves it.
   - **Jolt is given its settings in world space,** with b's half placed as b stands now.
     The recorded pose decides what "held" means.

4. **A joint with a break force or torque breaks, and carries only what it takes.**
   - **Each step, a joint's force is its impulse over the step** (Jolt's total lambda over
     h); its torque likewise.
   - **When one goes over its limit:**
     - The joint is removed.
     - It is marked `broken`, which is saved, and never made again.
     - A `JointBroken` event is sent.
   - **The impulse beyond its strength is given back.** Jolt has already applied the whole
     step's impulse when it is measured, so the share over the limit is taken back from
     both bodies. A blow that breaks a joint passes on F·h, not the blow.
   - **Why:** without it, a weld hit hard breaks, but the two bodies drift on together, as
     if it had held.

5. **A craft moves what is fixed to it.**
   - **What counts:** the dynamic bodies fixed to it, directly or through others,
     gathered each tick.
   - **What changes:**
     - Its flight assist asks for force by the whole mass, and torque by the whole inertia
       about the craft's centre of mass.
     - Its delta-v counts the whole mass: Tsiolkovsky with the carried mass on both sides.
   - **`CraftStatus::carried`** reports the mass carried.
   - **Hinged, ball-jointed and tethered bodies are not carried.** They move on their own.

6. **Docking is a port on a body and a system: PostSim "Docking".**
   - **A port:** a `plato.DockingPort` (one per body) has a position and an outward
     direction.
   - **When two free ports dock:**
     - They are in one frame, and within `range` of each other.
     - They face each other within `angle`.
     - Their points close slower than `speed`.
   - **What docking does:**
     - It makes a fixed joint between them, with the ports' `strength` as its break force.
       The joint is an entity named "docking: A + B", child of their frame, with a key
       saved in both ports.
     - It gives each body a key if it had none.
     - It sends a `Docking` event.
   - **Undocking:**
     - Setting either port's `undock` removes the joint.
     - The two are pushed apart at `push`, shared by their masses. A body that cannot move
       takes none of it.
     - A port docks again only once it has been twice its range from every other.
   - **A joint that breaks or is removed** parts the ports as well.
   - **Why "as they are now":** a port within range and angle is close enough. Pulling the
     ports exactly together would jerk the bodies.

7. **Rails (ADR 0030): a joined body is not demoted.** It stays off its rails while a joint
   holds it.

## What it gives

- **Tests (`tests/physics/test_joints.cpp`, 9 cases):**
  - **A fixed joint, over 2 s of spin and drift:** within 0.39 mm and 0.0005 rad of its
    pose. The boxes overlap without an impact, and momentum is kept.
  - **A hinge at 1 rad/s for 1 s:** 0.997 rad, its pin within 0.12 mm. Stopped at ±0.5 rad,
    it reached 0.4998 rad.
  - **A tether 10 m long:** free while slack, at most 10.00 m taut, momentum kept, the tug
    pulled along.
  - **A 5000 N weld:**
    - Kicked at 0.01 m/s, it holds.
    - Kicked at 20 m/s, it breaks carrying 600 kN. The other crate gets only 5000 N for a
      step, 1/12 m/s.
  - **A joint made again:** it pulls its body back to the recorded pose, to 0.25 mm.
  - **Refusals:** a missing key (a wait, made when the key appears), a shared key,
    different frames, no dynamic body, and the checks of every field.
  - **Docking:**
    - At 0.2 m/s it docks, and the station holds the ship still.
    - At 2 m/s the ship bounces off.
    - Undocked, the ship leaves at 0.2 m/s. Turned back too soon, it does not dock.
      Clear and back, it docks again.
  - **A craft with 1000 kg fixed to it:** its assist asks for 84 kN where it asked 44 kN
    alone, the same 40 m/s². Its delta-v drops from 206 to 105 m/s. The load moves with
    it.
  - **Rails:** a joined probe stays off its rails until the joint goes.
- **In the sandbox (the rigid body lab):**
  - **A station:**
    - A core and an arm, fixed together.
    - A solar panel on a sprung hinge, rocking.
    - A buoy on a 12 m line.
    - A port on each module.
  - **A supply pod** drifts into the arm's port, and docks at 8.3 s.
  - **The shuttle** has a port on its nose. Flown into the core's port, it docks; U undocks
    it.
  - **A tug of three parts:** a craft, a tank and cargo, held by 150 kN joints. A crash
    breaks them apart.
  - **Tab** now goes through the craft in turn.
  - **The stats panel shows:**
    - the joints;
    - what a craft carries;
    - whether its port is docked.

## Known limits

- **One port per body.**
- **Joints and constraints are Jolt's,** solved by iterating.
  - Very unequal masses (a 1 t shuttle on a 216 t station) take more iterations to be
    stiff. The defaults hold to a fraction of a millimetre here.
  - A long chain sags a little more than a stiff one would.
- **A hinge's own bending torque is not given back when it breaks,** only its force and
  the torque at its stops. Jolt keeps the bending impulse in a basis it does not expose.
- **Docking holds the bodies as they meet,** within the port's range and angle. It does not
  pull them square.
- **A craft's thrust acts at its own centre of mass, not the assembly's.** Its flight assist
  corrects the turning this causes.
- **Bodies in different frames cannot be joined.** Joined bodies change frame together
  (ADR 0032), and a joint waits while its bodies are in different frames.
- **Joints are checked against the keys every tick:** fine for hundreds.

## Left for later

- Several ports on a body, and ports that pull square as they close.
- Motors on hinges (doors that open, wheels that drive).
- Merging fixed bodies into one compound body, for very stiff ships.
- Joints across frames.
