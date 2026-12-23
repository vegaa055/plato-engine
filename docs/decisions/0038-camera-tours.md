# 0038: Tours: one zoom from a cockpit to colliding galaxies

- **Status:** accepted
- **Date:** 2026-12-22

## Context

Milestone 6 asks for one journey: start in a cockpit, zoom out to the real solar system on the
right date, switch to a galaxy collision, and see no jitter at any scale. The parts exist (ADRs
0033 to 0037). What was missing: a camera that can cross 15 powers of ten smoothly, a way from
one scenario into the next, a cockpit, and a measurement of "no visible jitter".

## Decisions

1. **A tour is a file**, `sandbox.Tour`: stages, each with a scenario and camera stops (when,
   which frame, how far, which way, how fast time goes, a caption). It lives in the sandbox:
   the engine has only the maths (`render/camera_path.hpp`).
2. **The logarithm of the distance is what is smooth.** A monotone cubic goes through it, so
   every scale gets its share of the time, the pace has no corners, and a zoom never goes back
   on itself.
3. **What is looked at moves as the distance grows.** From the ship to the Earth's centre is
   6,771 km. The view's middle covers that in proportion to the distance, so the ship stays
   in the middle until it is a speck.
4. **Coordinates are those of the nearer stop's frame.** Beside the ship the camera is measured
   from the ship, near the Earth from the Earth. The change from one to the other comes where
   both are exact enough for it not to show.
5. **Directions that suit any date:** `facing` on `plato.InitialEphemeris` turns a frame at the
   start so that its +x points at a body. The ship's orbit and the camera's headings are set in
   a frame that faces the Sun, so the Earth's day side is in view on every date.
6. **The ship is on rails** (`plato.Orbit`) in a frame of its own. Its cockpit is a prefab of
   148 boxes, cylinders and a ball, from a 9 m hull to lines standing 0.5 mm proud of a
   screen.
7. **Scenarios change behind a fade** (`FrameView::fade`): 2 s to black, load, and back. They
   have different units and nothing in common to blend.
8. **Orbits are drawn for bodies that gravity moves** (`sandbox.OrbitLine`): the ellipse a body is
   on at this moment, faded in and out by its size in the view. Its points crowd together
   towards the body, so it has no corners when seen from beside it.
9. **The user can always take over:** the right mouse button ends the tour where it is.

## Checked

- **The maths, in a test:** every frame of the zoom at 60 a second, with the sums the vertex
  shader does. The worst any corner of the ship, the Earth or the Sun is off is 0.0001 pixels at
  1080 lines. The camera's pace never changes by more than 0.0004 of the distance from
  one frame to the next, where its frame changes included.
- **The pictures, by `check_tour_jitter.py`:** at 16 moments, ten frames in which nothing moves
  by more than a fraction of a pixel. An edge may cross a pixel once. Where one goes back,
  something shook. Compared with how many pixels lie on edges, that gives the wobble's size: at
  most 0.001 pixels. GPUs round places on the screen to 1/256
  pixel. The same frames shuffled, as the control, show some 50 times as many.
- **Standing still in the flying ship:** it moves 128 m a tick, and not one pixel of the panel
  changes.
- **Speed:** 60 frames a second all the way with vertical sync on an RTX 2080 Ti, the change of
  scenario included.

## Consequences

- **The Earth's continents are invented** (`terrain.terra`). Real ones need elevation and colour
  data, which the terrain can already read as a heightmap.
- **The two galaxies are not where the solar system is:** there is a cut, not one space. One
  continuous space would need a Milky Way around the Sun.
- **No anti-aliasing yet** (Phase 7): edges are stepped, and thin lines crawl as they move. That is
  not jitter, but in motion it is what the eye notices first.
- **The jitter script needs a GPU,** so CI does not run it. CI runs the test of the maths and a day
  of the scenario.
