# 0024: Time control: long ticks, and integrators that switch

- **Status:** accepted
- **Date:** 2026-12-18

## Context

Phase 4.6 asks for pause, single step, time warp, and automatic integrator switching at high
warp. Pause, single step and a time scale existed, but the scale only ran more ticks, at
most 8 a frame. At 60 frames a second everything above x8 was dropped, silently.

A day a second is x86,400. No computer runs five million ticks a second, so at high warp a
tick has to cover more time. That must not make the simulation wrong, hold a frame up, or
make the result depend on how fast the computer is.

## Decisions

1. **Scales up to 4 run more ticks; above it, ticks get longer** (`FixedStepClock`).
   - A tick spans a whole number of normal tick lengths, its `stride`. Simulated time stays
     a count of tick lengths, so it does not drift at any warp.
   - The stride follows from the time scale and the limit (decision 4) alone, never from
     measured time.
   - There are then at most 240 ticks a second, whatever the warp.
   - A change of warp keeps the fraction of a tick, so nothing on screen jumps. A single
     step is always one normal tick.
2. **A system is told both lengths:** `SystemContext::dt`, this tick's, and `normal_dt`.
   Motion solved exactly (orbits, coasting craft, steady frames and spins) uses `dt`. Motion
   that is stepped splits `dt`, since a longer step is a larger error.
3. **Gravity switches integrator by the tick's length** (`plato.GravitySystem`).
   - Up to `warp_after` steps a tick (8), `integrator` takes the very steps it would have
     taken in normal ticks. The result is the same, bit for bit.
   - Beyond that `warp_integrator` takes over. It must be adaptive or have a `max_step`, so
     its step never grows just because the tick did.
   - **The default is Dormand-Prince,** which needs no knowledge of the system's scale. A
     system that has been measured can do better. For the star cluster, 0.2 s leapfrog
     steps cost 5 evaluations a simulated second, against Dormand-Prince's 13 for the same
     energy error (7e-6) and 60 in normal ticks (5e-8).
   - Switching is gravity's own doing, so a probe's drift runs on through it.
   - **Coasting craft fly the same path at any warp,** bit for bit. Patched conics used to
     look for the next sphere from wherever the last tick had got to, and found the crossing
     a rounding error apart. Each fly-by multiplies an error, so after an hour the warp
     decided whether the sandbox's courier crashed, escaped or flew on. The search now
     always starts where the segment does.
4. **What cannot take longer ticks holds the warp back, and is named** (`sim::WarpLimit`).
   - Before each frame's ticks the program asks each part for the longest tick it can take,
     and gives the clock the shortest. The clock runs at the scale that fits and drops
     nothing.
   - Gravity allows itself a budget of work per tick, counted in pulls. Counting work, not
     time, gives the same limits on any computer.
   - A fixed-step system's work is known in advance. An adaptive one's is taken from the
     tick before, so its ticks at most double from one to the next.
   - The alternative was to let systems fall behind. They would then disagree about what
     time it is.
5. **A world file holds its time** (`"time"`). Loading one sets the clock, so what is on
   rails is where it was when the rest was saved. ADR 0023 left this open; it replaces ADR
   0010's "the clock is not saved".

## Consequences

- **Tests** (`tests/sim/test_time_warp.cpp`, and the clock's and main loop's):
  - Strides of 1, 7, 8 and a changing mix give the same bits, with a source on rails.
  - A coasting craft ends in the same bits in ticks of 1 to 60,000 normal ones, fly-by
    after fly-by.
  - A satellite asked to run at x1,000,000 covers ten days in 66 frames, and ends about
    800 m from the exact orbit after some 4 million km.
  - Limits, switching both ways, saved times and invalid settings.
- **The sandbox:** `[` and `]` go from 1/16 to about a million, `\` returns to normal, and
  `--time-scale X` starts at X. The stats panel shows the scale reached and what holds it.
  - The star cluster holds the whole to x336, at 60 frames a second. Switching Gravity off
    in the panel lifts that.
  - The ship's engine holds it to x4 while it burns, being integrated one step a tick.
- **Cost:** a tick takes about 1.4 ms at x336, against 0.5 ms at normal speed. A coasting
  craft needs no limit: at x1,000,000 it costs at most about a millisecond a tick.
- **Known limits:**
  - If bodies on an adaptive integrator suddenly need far shorter steps, a tick overruns
    before the limit follows. In a ring of stars made to collapse, one tick took nine times
    the budget, and the limit had caught up two ticks later.
  - Dormand-Prince's energy error grows with time. A long run at high warp wants a
    symplectic `warp_integrator` with a `max_step`.
  - Between ticks, things are drawn in straight lines. A body that goes round in a few
    ticks is seen to cut corners, though it is where it should be at each tick.
  - Beyond `warp_after` steps, two runs of an N-body system agree bit for bit only if warp
    changes come at the same ticks. Replays will have to record them.
  - Saving and loading works a coasting craft's path out afresh, so it is the same only to
    rounding, and a few fly-bys later may not be.
- **Left for later:** rigid bodies (Phase 5) will hold warp to normal ticks while they touch.
