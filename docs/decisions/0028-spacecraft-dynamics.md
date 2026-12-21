# 0028: Spacecraft dynamics

- **Status:** accepted
- **Date:** 2026-12-21

## Context

Phase 5.3 asks for:
- A `ThrusterDef` and RCS.
- Mass properties that change as fuel burns (Tsiolkovsky).
- Reaction wheels.
- 6DOF flight assist, its PID controllers kept as data.

Since Phases 5.1 and 5.2, a rigid body moves in its frame's Jolt space and feels gravity
as forces (ADRs 0026 and 0027). A long tick is taken in normal steps, so anything that
pushes a body, or changes its mass, must act on every step, not once a tick.

## Decisions

1. **A craft is a rigid body with a `plato.Craft`, in the physics module.**
   - **`plato.CraftDef` holds:**
     - The dry mass and a full tank's fuel.
     - The thrusters, each a `plato.ThrusterDef` (thrust and Isp) mounted at a position,
       pushing in a direction, in the craft's axes (forward is −z).
     - The reaction wheels: the most torque and the most momentum about each axis.
     - A `plato.FlightAssistDef`, if it has one.
   - **Positions are scaled with the body, like its collider.**
   - **`plato.Craft` holds the fuel aboard and the wheels' momentum.** Physics writes them
     back, and a change made from outside (refuelling) is taken. Negative fuel means a full
     tank.
   - **`plato.CraftControls`:** the pilot's −1 to 1 per axis, to translate and rotate, with
     two assist switches.
   - **What a definition cannot do is a refusal of the body, as in ADR 0026:** a static or
     kinematic craft, a missing definition, or a missing thruster kind.
2. **Each physics step, before gravity:** controls, then wheels, then thrusters, then fuel.
   - **Without assist,** the controls ask for that fraction of the most force or torque the
     craft can give along each axis.
   - **With assist,** rotation asks for a rate of turn (`max_rate`), and translation asks
     for a velocity relative to the craft's frame (`max_speed`). Each is held by a PID
     controller.
     - The controller's output is an acceleration, so the gains suit any craft. The
       derivative is taken on the measurement, so a new target gives no kick, and the
       integral term is limited.
     - Torque is `Iα + ω × Iω` (Euler's equations).
     - **Translation assist also cancels gravity,** from the pull the body felt in its last
       step. Centred, it holds the craft still in its frame.
   - **The wheels take the torque first,** up to their most torque, and only as far as
     their momentum allows. They use no fuel.
   - **The thrusters take the rest, and the force.**
     - Each gets a throttle from 0 to 1, by least squares boxed to [0, 1]. It is solved by
       coordinate descent from all off, so thrusters that would only push against others
       never fire.
     - **Torque comes first:** if the thrusters cannot give both, the force is cut back
       along its own direction (by halving) until it fits with all of the torque. If the
       torque alone does not fit, it is cut back too.
     - The first version weighed torque 30 times as heavily instead. That made the problem
       ill-conditioned: a pure push then fired 964 N of thrust to give 771 N.
   - **The fuel burned sets the step's mass.** The craft has the mean of its mass before and
     after the step (a midpoint rule), and its inertia is scaled in proportion: the fuel is
     taken to be spread as the hull is. A tank that runs dry part way through a step burns
     what is left.
3. **The wheels' momentum turns with the craft.**
   - What they hold after the step is turned by the craft's rotation over the step: Jolt
     turns a body exactly by its end-of-step spin, which three fixed-point rounds predict.
     The craft takes the change as torque, so craft and wheels keep their total.
   - Taken first as `−ω × H` at the start-of-step spin, a precessing cube's total was off
     by 0.4% over 10 s. With the exact rotation it is off by 3.5 parts in 10⁵, which is
     Jolt's single-precision spin and rotation.
4. **What it shows:** `PhysicsWorld::craft_of` gives a `CraftStatus`:
   - mass, fuel and delta-v left;
   - force and torque given, and what was asked for;
   - each thruster's throttle and thrust;
   - the wheels' momentum.

## Consequences

- **Tests** (`tests/physics/test_craft.cpp`), against what mechanics says:
  - **Tsiolkovsky:** a burn to the last drop gives 2039.2347 m/s against 2039.2355
    (−3.9 × 10⁻⁷). It lasts 14.72 s against 14.71 s. Refuelled, the craft is heavy again.
  - **RCS:** a push gives exactly 800 N, with no torque and no thrust wasted, and the fuel
    burned is exact. A turn gives 800 N m with no force.
  - **Rotation assist:** holds 0.499999 of the 0.5 rad/s asked. Let go, it stops to
    4.6 × 10⁻⁹ rad/s.
  - **Reaction wheels, on a cube** (so Jolt's own tumble handling plays no part):
    - stopping a tumble keeps the total angular momentum to 3 × 10⁻⁷;
    - precessing with momentum held off the spin axis keeps it to 3.5 × 10⁻⁵;
    - saturated, they hold 2000 N m s and the craft turns no faster (1.199996 rad/s,
      2000 / I).
  - **Translation assist, hovering:** drifts 4 mm in 10 s against 0.5 m/s² of gravity. It
    burns 2.5465 kg, where m g t / vₑ says 2.5463. Asked for 5 m/s, it gets 4.9999.
  - **An engine off the centre of mass:** the 600 N m couple is cancelled to 2 × 10⁻¹⁰ N m.
    The force is cut back from 2800 N to 2600 N to do it.
  - **Determinism:** bit-identical with jobs and in long ticks.
- **Found along the way:** for a long body, Jolt's own tumble handling (its first-order
  gyroscopic step) lets the angular momentum drift by about 10⁻⁴ a second, more under
  strong torques. That is Jolt's, and it is why the wheel tests use a cube.
- **In the sandbox:**
  - A shuttle in the rigid body lab: 8 t dry, 2 t of fuel, a 60 kN main engine, 24 RCS
    thrusters of 1.5 kN, wheels and assist.
  - Tab takes its controls: WASD and Space/Left Ctrl move it, the arrows pitch and yaw, Q/E
    roll, T holds its velocity. A camera that follows (F) follows what the keys fly.
  - Firing thrusters draw plumes as long as the square root of their thrust.
  - The stats panel shows its mass, fuel, delta-v, thrust, wheels and assist.
- **Known limits:**
  - Thrusters respond at once: no spool-up, no minimum throttle, no gimbal.
  - The centre of mass does not move as fuel burns.
  - The wheels' own inertia is not added to the craft's.
  - Assist's gravity cancelling lags a step behind the gravity it cancels.
  - The allocation is least squares, not fuel-optimal: when several sets of throttles give
    the same force and torque, it does not pick the cheapest.
- **Left for later:**
  - Contact damage (5.4).
  - Docking and multi-part craft (5.6).
  - Autopilots: burns along orbits, matching a target's velocity.
