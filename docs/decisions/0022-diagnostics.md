# 0022: Diagnostics: gravity probes

- **Status:** accepted
- **Date:** 2026-12-18

## Context

Phase 4.4 asks for probes of total energy, linear and angular momentum, live graphs and
CSV export. They answer one question while the simulation runs: is it still right?

Gravity keeps all three for an isolated system, so whatever they do is error. They have to:
- be exact enough to show leapfrog's error (1e-8) and momentum's rounding (1e-16);
- cost little beside the simulation, and change nothing in it;
- work headless, since `simrun` (4.7) writes the same numbers.

## Decisions

1. **The potential has a kernel of its own** (`sim::gravity_potentials`), with the same four
   lanes as the pull (ADR 0021).
   - SSE2, scalar and jobs therefore give the same bits.
   - It is softened as the pull is. The energy of a softened system is only kept if both
     are softened alike.
   - Each body's own source is left out by its index. At softening eps a body sits -gm/eps
     deep in its own well; adding that and subtracting it again would cost digits.
2. **`sim::measure_system` gives a system's totals** (`SystemTotals`): mass, kinetic and
   potential energy, momentum, angular momentum about the system's origin, and the centre
   of mass.
   - **Units:** SI, with masses gm / G.
   - **Test particles** have no mass and count for nothing. If no moving body has mass, each
     counts as 1 kg, so a probe about a held sun still has an energy to watch.
   - **Held bodies** (sources that do not move) take momentum. The totals say whether
     gravity keeps the momentum and the angular momentum, and the graphs leave out what it
     does not.
3. **Drift is relative to sizes that do not cancel** (`Drift`).
   - **Energy:** (E - E0) / |E0|, the usual measure, with its sign. If the kinetic and
     potential energies all but cancel at the start, their sizes' sum is used instead.
   - **Momenta:** the change over the sum of m |v| (or m |x| |v|). The momentum itself is
     often 0, as for a cluster at rest.
4. **`plato.GravityProbe{every_s, samples}` sits beside `plato.GravitySystem`.**
   - "Gravity" takes the samples itself: the first before the first step, so nothing is
     missed, and the others at the ends of ticks.
   - Samples are due at multiples of `every_s` from the start, so rounding never adds up.
   - The probe is data, saved with the world. Its measurements are derived and are not.
5. **Anything but gravity starts the measurement afresh.**
   - A body moved by hand, joining or leaving, or a gm or the softening edited, changes the
     energy without any error. `GravityRun::epoch` counts those changes, found by comparing
     the world with what the last tick left; a probe restarts when it moves on.
   - Changing the integrator does not restart it: its error is what the probe is for.
6. **A whole run in bounded memory** (`ThinnedHistory`, core).
   - Once full, it drops every other sample and keeps half as many from then on, so a graph
     or a CSV always spans the run from its start.
   - A ring buffer would lose the start, where slow drift is measured from.
   - The worst drift is taken over every sample, kept or not.
7. **CSV with units in the column names** (`time_s`, `energy_j`, ...), a first column for the
   system's name, and numbers written in full, so reading them gives the same doubles.
8. **ImPlot v1.1** (MIT), in `plato::ui` beside Dear ImGui. `sim` does not know of it.

## Consequences

- **Tests** (`tests/sim/test_diagnostics.cpp`, `tests/core/test_thinned_history.cpp`):
  - Potentials match a plain sum to 1e-13, and every kernel gives the same bits.
  - Totals match worked answers, with and without softening, held bodies and test
    particles.
  - Over 20 orbits at e = 0.5 (500 steps each), the worst energy drift is 2e-2 for
    semi-implicit Euler, 1e-4 for leapfrog and 2e-7 for Yoshida4. All three keep both
    momenta to about 1e-14.
  - A probed run ends bit for bit as one without a probe, and its CSV is the same with jobs
    or without.
  - Each kind of outside change restarts a probe; another integrator does not.
- **The sandbox:**
  - The Diagnostics window (F4, `--diagnostics`) graphs each probed system and the orbit
    lab's energy errors, one line an integrator.
  - Its export button writes `bin/diagnostics/<system>.csv`; `--probe-csv FILE` writes every
    probe's samples at exit, headless too.
  - The star cluster is sampled every 0.1 s. Its energy drift stays within 4e-8 over 25 s,
    and its momenta at rounding (1e-16).
- **Cost:** a sample is one more sum over every pair, about what leapfrog's tick costs, so
  probing a large system every tick roughly doubles its time. `every_s` is there for that.
- **Left for later:**
  - A scenario's `probes` list, and other kinds of probe (a body's distance, its orbital
    elements), with `simrun` (4.7).
  - The energy of systems within one another: each is measured alone (4.5 decides who
    feels whom).
