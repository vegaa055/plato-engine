# 0020: Integrators

- **Status:** accepted
- **Date:** 2026-12-18

## Context

Phase 4.2 adds the integrator library: semi-implicit Euler, velocity Verlet/leapfrog,
Yoshida 4th order, RK4 and Dormand–Prince RK45, chosen through an `IntegratorDef`.

N-body gravity (4.3), the diagnostics (4.4) and time control (4.6) all build on these
methods. They need to:
- take many bodies at once, since gravity is computed over every pair;
- be deterministic, so the same run gives the same bits;
- not allocate per step;
- be checked against known answers (ARCHITECTURE §1.6).

## Decisions

1. **One problem shape: x' = v, v' = a(t, x, v) for N bodies, structure-of-arrays.**
   - **The state:** `sim::ParticleState` holds the time and two arrays, positions and
     velocities, in one frame.
   - **The acceleration function** (`AccelerationFn`) fills every body's acceleration in
     one call. Gravity sums all pairs together, and SIMD and jobs in 4.3 stay inside that
     function.
   - **`FunctionRef`:** the function is passed as a `FunctionRef`, a new non-owning
     callable reference in core: one indirect call per evaluation and no allocation,
     unlike `std::function`.
2. **Five methods behind one `sim::Integrator`.**
   - **The methods** (order, then acceleration evaluations per step):
     - `semi_implicit_euler`: order 1, 1 evaluation. Kick, then drift.
     - `leapfrog`: order 2, 1 evaluation.
     - `yoshida4`: order 4, 3 evaluations. Yoshida's composition of three leapfrog
       steps (1990).
     - `rk4`: order 4, 4 evaluations. Classic Runge–Kutta.
     - `dormand_prince45`: order 5 with an embedded order-4 estimate, adaptive, 6
       evaluations (7 stages, the last reused as the next step's first).
   - **Leapfrog form:** leapfrog is the drift-kick-drift (position) form of velocity
     Verlet. It needs one evaluation per step, the same as the kick-drift-kick form, but
     carries no acceleration between steps, which would go stale whenever something
     else edits the state.
   - **Yoshida4** is built on the same drift-kick-drift form.
3. **`advance(state, dt, acceleration)` always lands on `time + dt` exactly.**
   - **Fixed-step methods** take `ceil(dt / max_step)` equal steps, or one step without
     a `max_step`. Each step's start time is computed afresh, not summed, so it does not
     drift.
   - **Dormand–Prince** takes as many steps as its tolerances need:
     - It accepts a step when the root mean square of the scaled errors is at most 1.
       Each position and velocity component is scaled by its absolute tolerance plus
       `relative_tolerance` times its value. Positions and velocities have separate
       absolute tolerances because their units differ.
     - The next step is `0.9 err^(-1/5)` times this one, kept between 0.2× and 5×, and
       never longer right after a rejection.
     - It carries its step from one `advance` to the next, so a 60 Hz tick does not
       restart it.
     - A last step cut short to land on the end time does not shrink the step it
       carries.
     - A step at `min_step` is accepted even when it misses the tolerances, and
       `tolerance_missed` says so.
   - **Stats:** every call returns `StepStats` (steps, rejections, evaluations, the
     shortest and longest steps), and the integrator keeps running totals.
4. **`plato.IntegratorDef@1` is a definition:**
   - `method`, `max_step`, and Dormand–Prince's `relative_tolerance`,
     `position_tolerance`, `velocity_tolerance` and `min_step`.
   - The method is a string, like a material's shading, so files read plainly; `validate()`
     refuses an unknown name.
   - It is an asset (`sandbox.integrators.yoshida4`), and it will be part of a scenario
     (§4.2 of the architecture).
5. **What each kind is for.**
   - **Symplectic methods** (Euler, leapfrog, Yoshida4) keep an orbit's energy error
     bounded over any number of orbits: right for long runs at a fixed step. They assume
     the force depends on position only. They still accept a velocity-dependent one
     (drag), but lose that property.
   - **Runge–Kutta methods** take any force at full order, but their energy error grows
     steadily.
   - **Dormand–Prince** is for close approaches and for answers to a stated accuracy.
6. **The tests check known answers (`tests/sim/test_integrators.cpp`):**
   - **Order:** halving the step divides a harmonic oscillator's error by 2^order. The
     measured orders are 1.00, 2.00, 4.00, 4.00 and 4.94, which confirms the
     Dormand–Prince coefficients.
   - **A thousand periods:** a circular orbit comes back to within 0.083 (leapfrog,
     1,000 steps an orbit) and 0.0049 (Yoshida4, 200 steps) of its start, a phase error
     only. The radius holds to 1e-9 and 2e-13.
   - **Bounded energy:** on an eccentric orbit (e = 0.5, 100 steps), the energy error
     over orbits 990–1,000 is the same as over orbits 0–10 for leapfrog and Yoshida4,
     while RK4's grows 100 times.
   - **Figure-8:** the three-body orbit (Chenciner–Montgomery) returns to within 2e-7
     each period for five periods.
   - **Adaptive steps:** through an e = 0.9 orbit, Dormand–Prince's steps range over
     200× and it returns to within 4e-9 in 3,109 evaluations. RK4 needs 80,000 for
     6.6e-8.
   - **Also:** tighter tolerances give smaller errors, a damped spring matches its exact
     solution, and runs are bit-identical.

## Consequences

- **The sandbox's orbit lab** (`apps/sandbox/orbit_lab.*`, a `sandbox.OrbitLab` frame
  with five `sandbox.OrbitLane` children):
  - Each lane flies the same eccentric orbit with one of the five integrators, at the
    same coarse step.
  - Each lane is drawn as a trail over its exact ellipse, and the stats panel lists
    steps, evaluations and the worst energy error.
  - At 48 steps an orbit, Euler's orbit swings round, leapfrog's turns slowly, RK4's
    shrinks, and Yoshida4 and Dormand–Prince stay on theirs.
  - Changing the lab, or an integrator's file, restarts the lanes.
  - `--camera-frame "orbit lab"` starts there.
- The ship still integrates its own velocity with semi-implicit Euler. The headless
  check measures exactly that error, so it stays as it is until bodies move through
  the sim module in 4.3.
- A Dormand–Prince bug the tests found: a last step clipped to the end time can come
  out a rounding error longer than `min_step`. It was then rejected, then lengthened
  back to `min_step` and clipped again, forever. Whether a step is at the floor is now
  judged on the step before clipping, and the `min_step` test covers it.
