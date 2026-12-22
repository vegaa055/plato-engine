# 0033: Barnes-Hut gravity

- **Status:** accepted
- **Date:** 2026-12-22

## Context

Phase 6.1 asks for octree gravity, O(N log N), with θ tunable in the scenario and its
accuracy compared against the direct sum. The direct sum (ADR 0021) takes 29 ms an
evaluation for 10,000 bodies on the development machine: too slow for a 60 Hz tick.

It has to keep what the direct sum promises: the same bits from SIMD and scalar code, with
jobs or without, run after run.

## Decisions

1. **`plato.GravitySystem.theta` switches the tree on,** so it is data: a scenario sets it.
   - **0 (the default) is the direct sum,** so every existing world runs as it did.
   - **At most 1.** Beyond that a body could take a cell it is inside as a whole.
   - **Below 1,000 sources the direct sum is used anyway.** It is exact, and as fast there.
2. **The tree is made afresh for every evaluation** (`sim::GravityTree`): the bodies have
   moved.
   - **Sources are sorted by Morton key,** 21 bits an axis, with a radix sort. Every octree
     cell is then a run of the sorted sources.
   - **Cells are split at the first bit their keys differ in,** so a tight pair a long way
     from everything makes one cell, not a chain of them.
   - **Leaves hold up to 8 sources.**
3. **A cell taken whole is a point mass and its second moments** (a quadrupole).
   - **The softening goes through the expansion exactly,** so a softened cell pulls as its
     softened sources do, to second order in its size.
   - **Why a quadrupole:** without it the typical error is 2 times larger at θ 1, 4 times at
     0.5 and 7 times at 0.3 (10,000 bodies). Counting a cell as three pulls with it and one
     without, the same error costs about the same work near 1e-3, and about a fifth less
     with it near 3e-4 and below. So it pays where accuracy is wanted, and not by much.
4. **A cell is taken whole beyond l / θ + δ** (Barnes 1994): l is the size of the box round
   its sources, δ how far its centre of mass is from the middle of that box. The plain rule
   l / d < θ can fail badly for a cell with its mass in one corner.
5. **Targets walk the tree in groups** of up to 64 neighbours.
   - **A group has one list,** measured from the nearest point of the box round it, so no
     member gets a cell it would have opened itself.
   - **Opened leaves go through the direct kernel.** Cells have a kernel of their own with
     the same four lanes, written once for SSE2 and scalar pairs.
   - **Jobs share out the groups,** which do not depend on them. So nothing else does.
6. **Energy is still measured with the direct potential** (ADR 0022). A probe then sees the
   tree's error instead of sharing it. That is O(N²) a sample: give a big system's probe an
   `every_s`.
7. **`compare_with_direct()` says how far off the tree is.** `simrun` prints it at the end
   of a run, and `--theta X` runs the same scenario at another θ. The stats panel has a
   button for it.
8. **`plato.InitialCluster` makes a Plummer sphere when a world is loaded.**
   - **Why:** 10,000 stars written out are megabytes of JSON.
   - **The entity is the pattern:** each star is a copy of its components, with its own
     place, velocity and share of the gm. `plato.Key` is not copied.
   - **It is applied once and removed,** as `plato.InitialOrbit` is. A saved world holds the
     stars themselves.
9. **An entity knows its last child.** Adding a child walked the whole list of them, so
   10,000 siblings took 50 million steps.

## Measured

**Accuracy,** 4,096 bodies, unsoftened (`tests/sim/test_gravity_tree.cpp`). Typical is the
rms error over the rms pull. Worst is one body's error over the pull on it.

| θ | Plummer: typical | worst | Uniform cube: typical | worst |
|---|---|---|---|---|
| 1.0 | 3.8e-3 | 1.2e-1 | 4.9e-3 | 2.4e-1 |
| 0.7 | 1.3e-3 | 2.4e-2 | 1.2e-3 | 1.2e-1 |
| 0.5 | 4.0e-4 | 4.8e-3 | 3.3e-4 | 3.7e-2 |
| 0.3 | 6.6e-5 | 8.1e-4 | 5.3e-5 | 2.5e-3 |
| 0.1 | 8.6e-7 | 7.6e-6 | 8.4e-7 | 4.8e-5 |

The cube's worst are bodies near its middle, where the pulls on them all but cancel.

**Speed,** one evaluation at θ 0.6, a Plummer sphere, Release build, 12 hardware threads:

| Bodies | Tree, 1 thread | Direct, 1 thread | Tree, all | Direct, all |
|---|---|---|---|---|
| 1,000 | 1.6 ms | 1.7 ms | 0.47 ms | 0.4 ms |
| 4,000 | 13 ms | 27 ms | 2.6 ms | 4.6 ms |
| 10,000 | 45 ms | 173 ms | 7.6 ms | 29 ms |
| 40,000 | 239 ms | not measured | 42 ms | not measured |

Leaves of 4 to 16 sources and groups of 8 to 128 targets were tried. The time is nearly flat
from 32 to 64 targets; 64 has a third less error.

**In a run:**
- **1,000 bodies for 10 s:** the energy drifts 1.7e-4 with the tree and with the direct sum.
  Momentum drifts 3e-5 with the tree, against rounding.
- **`cluster_collision`** (10,000 bodies, θ 0.8) for its 60 s: energy drifts 4.9e-4, and it
  runs 6 times faster than real time. The sandbox shows it at 59 fps at normal speed; at
  4 times (θ 0.6) it fell to 11 fps, because the ticks no longer fit in a frame.
- **One thread or all of them** end with the same state hash.

## Known limits

- **Momentum is not kept exactly.** Two bodies' pulls on each other are worked out apart.
- **The tree is built on one thread,** so more threads help the walk and not the build.
- **Bodies closer than 2⁻²¹ of the whole system's size share a leaf.** The result is still
  right, but a system with thousands of them in one such place is slow.
- **A cluster starts a little out of balance:** softening and the cutoff are not in the
  distribution its stars are drawn from.

## Left for later

- 10⁵ to 10⁶ particles on the GPU (Phase 6.2).
- Individual time steps per body.
- An AVX kernel, and a fast multipole method that keeps momentum.
