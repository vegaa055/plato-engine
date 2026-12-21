# 0025: Scenarios, and `simrun`

- **Status:** accepted
- **Date:** 2026-12-21

## Context

Phase 4.7 asks for a headless runner, `simrun scenario.json --out run.csv`, that reads the
same scenario files as the sandbox. Milestone 4 asks for a Sun–Earth–Moon scenario that runs
in the sandbox at any warp, with orbit lines and an energy graph, and headless from `simrun`.
The physics truth tests include "the same scenario run twice produces bit-identical snapshot
hashes".

The sandbox already reads world files (ADR 0010) and saves its probes as CSV (ADR 0022).
What was missing:
- A file that says how long to run and what to record.
- A way to start a body on an orbit without working out its state vector by hand.
- A program that runs it with no window.
- A hash of the state.

## Decisions

1. **A scenario is a world plus how to run it** (`plato.Scenario`, `sim::ScenarioDef`).
   - It holds `duration`, `tick` (0 means the normal 1/60 s), `record`, and `world`, an
     ordinary world file's contents.
   - `record` lists the `every` (in s), the `bodies` whose state to write, the body they are
     measured `relative_to`, and the gravity `systems` whose drift to write.
   - The duration and the recording interval must be whole numbers of ticks. A run's time is
     `start + ticks × tick`, a count and not a sum, as in ADR 0024.
   - The sandbox reads the same file (`--scenario FILE`) and uses its world. The length and
     the record are for `simrun`.
2. **Bodies are prefabs** (`assets/bodies/`). `body.sun`, `body.earth` and `body.moon` hold
   only a name, a `plato.Transform` and a `plato.GravitySource` (gm and radius). A scenario
   adds what moves them and what draws them.
3. **A starting orbit is given as elements** (`plato.InitialOrbit`: `around`, `elements`).
   - It goes round a sibling named in `around`, or round the parent if `around` is empty.
     When the world is loaded it is turned into a position and a velocity
     (`plato.GravityAffected` or `plato.Coast`), then removed.
   - **The elements are those of the body's centre of mass with its satellites,** the
     siblings that go round it. An ephemeris gives the Earth–Moon barycentre's orbit about
     the Sun in the same way.
   - Each satellite's elements are about the body. The body is moved back by the
     satellite's share of the mass, so the centre of mass keeps its orbit. The gm used is
     that of the body it goes round plus that of the body and its satellites.
   - Placing only the Earth on its orbit, then the Moon round it, gave the pair the Moon's
     momentum, about 12 m/s. The Earth then went round 1.00047 times in a Julian year
     against 0.99998 for the real sidereal year. With the centre of mass placed, it goes
     round 0.999981 times.
   - A body with no initial orbit stays where its file puts it, whatever goes round it. All
     states are worked out before any is applied, in whatever order the file lists them.
     A circle of siblings going round each other is refused.
4. **`simrun` skips what it cannot simulate, and names it.**
   - It knows the engine's components and none of a program's own. A component it does not
     know, such as `sandbox.Model` or `sandbox.Traced`, is skipped and listed
     (`SpawnContext::skip_unknown`).
   - An unknown `plato.*` component is still an error: it is a typo or a newer file.
5. **The CSV is one row per `every`, at full precision.**
   - The first column is `time_s`. Then, for each body, `x_m`, `y_m`, `z_m`, `vx_mps`,
     `vy_mps` and `vz_mps`, on the world's axes, relative to `relative_to`. Then, for each
     system, its energy, momentum and angular-momentum drift since the start.
   - A body's state is found through its frames (ADR 0019), its rails and its parents that
     are not frames (`sim::world_state`).
   - Numbers are written in the shortest form that reads back to the same double, so a CSV
     compares bit for bit.
6. **The state hash is FNV-1a 64 of the saved world** (`sim::state_hash`). The world is
   saved as it would be to a file (ADR 0010), at its time, and the JSON is hashed. Everything
   that is saved counts, and nothing that is not. Equal hashes mean equal states, to the bit.
7. **A run is a library type, and `simrun` a thin program over it** (`sim::ScenarioRun`).
   Tests run scenarios the same way `simrun` does. Gravity's first measurement is taken
   before the first tick (`sim::start_gravity`), so the first row has drift 0.
   - `simrun SCENARIO [--out FILE] [--duration S] [--threads N] [--no-parallel] [--assets
     DIR] [--quiet]`. It prints progress, each system's worst drift, and the state hash, and
     exits with 1 on any error.

## Consequences

- **The Sun–Earth–Moon scenario** (`assets/scenarios/sun_earth_moon.scenario.json`):
  - A year in hourly ticks: Yoshida 4 with 600 s steps, and 3,600 s steps under warp.
  - `simrun` runs it in 0.25 s, 128 million times faster than real time, and writes 366
    daily rows. The worst energy drift is 4e-14.
  - The Earth's distance from the Sun runs from 147.10 to 152.10 million km, as in the
    sky.
  - Without the Sun, the Moon keeps to 363,295–405,500 km, against the exact
    363,296–405,502. Its month is 27.283 days, sampled daily, against 27.284.
- **In the sandbox:** `--scenario FILE --camera-frame "solar system" --time-scale 1048576`
  shows the year going by. The Earth's orbit line is drawn by `sandbox.Traced`, and the
  energy drift graph is under F4. The sandbox's ship is now optional.
- **Tests** (`tests/sim/test_scenario.cpp`):
  - Checks on the definition.
  - Placement: elements back from states to 1e-12, centres of mass, and every refusal.
  - States through frames, rails and parents that are not frames.
  - The CSV's columns and times.
  - Determinism: the same CSV and hash twice, with jobs, and in 1 s and 5 s ticks.
  - Skipping unknown components.
  - The shipped scenario run for a year against the sky.
  - CTest also runs `simrun` on the shipped scenario for 30 days.
- **Known limits:**
  - The Moon's elements are average ones taken as the exact state of one moment. The Sun
    then swings it between 346,000 and 423,000 km, against the real Moon's 356,000 to
    407,000. Better starting states need an ephemeris.
  - At true size the bodies are a pixel or two at the distances the camera starts from.
    The orbit lines show where they are.
  - `simrun` writes rows only between ticks, so `every` must be a whole number of ticks.
  - The hash depends on how the world is saved. A change to a component's saved form
    changes every hash, even with the same physics.
- **Left for later:**
  - A full planetary scenario from an ephemeris.
  - Comparing a run with a stored reference in CI.
