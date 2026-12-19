# 0023: Orbits: conics, patched conics and rails

- **Status:** accepted
- **Date:** 2026-12-18

## Context

Phase 4.5 asks for the orbital toolkit: states to Keplerian elements and back, a solver for
Kepler's equation, bodies on rails, spheres of influence, Lagrange points and lines that
show where things will go.

Stepping gravity (ADR 0021) is the truth, but it is the wrong tool for some jobs:
- a moon whose orbit is known need not be stepped, and must not drift;
- time warp (4.6) needs motion that is right at any tick length;
- a line showing the next hour must be had at once, not by simulating an hour.

## Decisions

1. **Elements are measured from the frame's x-z plane, north +y** (`sim::OrbitalElements`).
   - The engine is y-up and astronomers' tables are z-up. Elements from a table go in
     unchanged; a vector (x, y, z) from such data is (x, z, -y) here.
   - Angles come from atan2 throughout: an acos loses half its digits near 0.
   - An angle with no meaning (the node of a flat orbit, the periapsis of a circle) is 0.
   - A parabola and a straight fall have no such elements, and `elements_of` says so.
2. **`sim::Conic` is an orbit through a known state, of any kind**, by universal variables.
   - Ellipses, parabolas and hyperbolas share one set of formulas, so nothing goes wrong
     near e = 1.
   - Every root is bracketed and solved by Newton's method, falling back to halving, so no
     solver can run away.
   - It also answers "when does it pass this distance?" in closed form, which is how a
     craft leaves a sphere or meets a surface.
3. **Patched conics are a list of segments** (`sim::ConicPath`), each a conic about one body
   with the moment it ends and why.
   - **One body pulls at a time**, the one whose sphere of influence the craft is in.
   - **In at one extent, out at 1.1**, as reference frames do (ADR 0019). One rule for both
     means a craft's frame is always its primary's.
   - **Entries are never missed.** The search steps no further than the two bodies could
     travel before meeting, so a fast pass through a small sphere is found whatever the
     tick.
4. **Being in a body's frame is being its child.** A celestial body is an entity with
   `plato.GravitySource` and a `plato.ReferenceFrame` that does not turn.
   - **`plato.Orbit`** puts an entity on rails about its parent. It sets the frame's
     velocity, and its extent to its sphere of influence.
   - **`plato.Coast`** is a craft. When its path crosses into another sphere it changes
     parents, with its position and velocity measured from there.
   - Nothing new has to say which body something belongs to: the hierarchy does.
5. **The path shown is the path flown.** "Coast" works the path out once, keeps it ahead by
   `lookahead`, and moves the craft along it. Only a burn, an edit or a changed body
   works it out again. A prediction that is computed apart from the motion would disagree
   with it in time; this one cannot.
6. **N-body gravity takes sources on rails.** A source with a `plato.Orbit` is evaluated at
   each stage of a step, so test particles feel it where it is at that moment. Its motion
   is not an outside change, so probes run on.
7. **`GravitySource` gains a `radius`.** A coasting craft comes to rest where its path meets
   that surface. Real contact is Phase 5.

## Consequences

- **Tests** (`tests/sim/test_orbit.cpp`, `test_patched_conics.cpp`, `test_rails.cpp`):
  - Elements to a state and back: within 2e-14 over 20,000 random orbits, ellipses and
    hyperbolas (the roadmap asks for 1e-12).
  - Conics match Dormand-Prince to 1e-9 for every shape, an exact parabola included.
  - A body 10,000 km off the Sun-Earth L4 stays within 0.022 AU of it for a century. One
    100 km off L1 is 0.044 AU away within two years.
  - The spheres of influence of the Earth and the Moon, and the Sun-Earth L1 and L2, come
    out at their textbook values.
  - Random paths among two moons meet their spheres no later than a fixed-step search finds
    them there.
  - A craft flown tick by tick, and in one leap, ends in the same place.
- **Accuracy of patched conics.** Measured against N-body gravity on flights to the Moon:
  - under 2% of the craft's distance until it reaches the Moon's sphere;
  - after a close fly-by, some 8 to 19% two days later and 14 to 81% by day 12, since a
    fly-by multiplies any error.
  - So they are for planning, for showing and for distant traffic. A path that must be
    right is flown in a `plato.GravitySystem`.
- **Cost:** "Orbits" and "Coast" take about 0.015 ms and 0.01 ms a tick in the sandbox. A
  path that could meet a moon is searched from end to end, so a leap costs in proportion to
  the time it spans: a thousand years of one is billions of steps. Orbits cost the same
  for any leap.
- **The sandbox:** a planet with a moon and a relay on rails, and a courier that coasts from
  one to the other and back (`--camera-frame planet`, or `"planet's moon"`).
  - Debug drawing shows the orbits, the sphere of influence, the Lagrange points (green if
    stable) and the courier's path.
  - The stats panel's Orbits section says what the courier meets next, and burns.
- **Left for later:**
  - Saved worlds do not hold the clock. A quick save loaded later in a run puts the moon
    where it is now, but the courier where it was then. (Done in 4.6, ADR 0024.)
  - `plato.Coast` and `plato.GravityAffected` are separate: changing from rails to
    simulation near the action is 5.5.
  - Bodies' masses and orbits are typed in by hand until scenarios (4.7) bring `body.earth`
    and the rest.
