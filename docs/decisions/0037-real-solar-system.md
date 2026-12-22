# 0037: The real solar system and night sky

- **Status:** accepted
- **Date:** 2026-12-22

## Context

Phase 6.5 asks for the real sky: where the Sun, Moon and planets are on a date, and the stars
behind them. That takes an ephemeris, time scales to look it up with, a star catalogue, and an
answer to who moves the planets: the ephemeris or our own gravity.

## Decisions

1. **JPL's DE440 ephemeris, read by CSPICE** (NAIF's own library), in a new module,
   `engine/astro`. No other module sees CSPICE. It is Fortran turned into C, with globals
   throughout: every call is behind one lock, one `Ephemeris` can be open at a time, and its
   errors come back as `Result`s instead of ending the program.
2. **The build fetches it.** `cmake/PlatoAstronomy.cmake` downloads CSPICE (43 MB), the short
   DE440 file (33 MB, 1849 to 2150) and three small text files from NAIF, each checked against a
   SHA-256 in the script, once for all configurations (`build/downloads`). CSPICE is compiled
   from source, so one download serves every platform: only the 574 of its 2,229 files we need
   (`tools/astro/list_cspice_sources.py` lists them), about ten seconds instead of minutes.
3. **Time scales are our own, not ERFA's** (`astro/time_scales.hpp`). We need UTC to TDB and
   back: a table of leap seconds and one sine term. It agrees with CSPICE's own conversion to a
   microsecond. A new leap second means a new line in the table; none is planned.
   Simulated seconds are TDB seconds.
4. **The ephemeris places; the simulation moves.** `plato.Epoch` gives a world its date at time
   0. `plato.InitialEphemeris` gives an entity its position and velocity then, once, as
   `plato.InitialOrbit` does from elements. After that gravity moves it, so a ship, a moved
   planet or a rogue star has the effect it should have. `--date` starts the same scenario on
   another day. A saved world has nothing left to place, and goes on as it was.
5. **Axes:** +x is the vernal equinox of J2000 and +y the north pole of the ecliptic
   (`core/celestial_axes.hpp`): the planets lie about the x-z plane, as our scenarios always
   had them.
6. **A body that gravity moves can be a reference frame.** Its frame's velocity is now the one
   gravity gives it, so each planet carries its own frame, and a turning "ground" frame in it.
7. **Stars from the HYG catalogue 4.1**, cut to the 8,920 that can be seen (magnitude 6.5), as
   a definition file (`plato.StarCatalog`, 286 KB). HYG is licensed CC BY-SA 4.0, so the file
   is too: it stands alone in `assets/sky/` with its credit and licence beside it. A sky names
   a catalogue or generates its stars, as before. Colours come from B−V (Ballesteros 2012).
8. **Sunlight comes from the Sun** where a scene marks one (`sandbox.SunLight`): its direction
   and the size of its disc, as seen from the camera.
9. **Planets stay visible as points:** `min_pixels` on a sandbox model is the smallest it is
   drawn. From the Earth, Mars is
   less than a tenth of a pixel wide.

## Checked

- **Eclipses:** the axis of the Moon's shadow falls within 0.4° of where the eclipses of 1999,
  2017, 2024 and 2026 were greatest. That tests the ephemeris, time scales, axes and the
  Earth's turning together.
- **A year of our gravity** (Sun, planets, Moon and Pluto from 22 December 2026, steps of 600
  s) against the ephemeris, distance from the Sun:

  | After | Mercury | Venus | Earth | Mars | Jupiter to Pluto | Moon, from the Earth |
  |---|---|---|---|---|---|---|
  | 30 days | 9.2 km | 1.7 km | 0.6 km | 0.1 km | 2 m | 1.0 km |
  | 1 year | 57 km | 98 km | 61 km | 29 km | 0.2 to 0.4 km | 13 km |

  Half the step moves Mercury by 145 m, the Moon by 227 m and the others by 3 m at most, so
  the steps are not what is off. What we leave out is: relativity, the asteroids, the
  flattening of the planets. Energy drifts by 5 × 10⁻¹⁴.
- **Pictures:** from Kentucky at 18:26:40 UTC on 21 August 2017 the Moon covers the Sun with
  Regulus just east of it; Orion, Sirius, the Hyades and the Pleiades have their shapes.
- **Linux:** the listed CSPICE sources compile with Clang for Linux, and the result ran there
  and read the same files.

## Consequences

- **The first configure needs the network** and downloads 77 MB. Without it, put the files into
  `build/downloads` by hand; the error says which. CI keeps them between runs.
- **Mars and beyond are their systems' centres of mass,** moons included: that is what the short
  DE440 file has. Pluto's lies 2,100 km from Pluto itself, the others' within the planet.
- **No light time or aberration:** things are drawn where they are, not where they were when
  the light left. The Sun is 20″ off, a hundredth of its width.
- **A planet drawn as a point is brighter than it should be:** Uranus outshines Sirius.
  Real magnitudes would need the planets drawn as the stars are.
- **Stars do not move:** neither their own motion nor parallax. Inside the solar system and
  within some centuries of 2000 that does not show.
- **The Earth's turning is the IAU's simple model** (pck00011), good to some hundredths of a
  degree now and to about a quarter of one in 1900. Precise work would need the Earth orientation files.
