# 0036: Extreme depth range

- **Status:** accepted
- **Date:** 2026-12-22

## Context

Phase 6.4 asks for one picture that holds from 1 mm to 1 AU, and names two ways to get it:
logarithmic depth or multi-frustum rendering. ADR 0005 chose reverse-Z in 32-bit floats with
no far plane, which should already be good over a wide range. So we built the test scene
first, and added only what it showed to be missing.

## The test

`assets/scenarios/depth_range.scenario.json` (made by `tools/scenes/make_depth_range.py`) has a
column of plates for every power of ten from 1 mm to 1 AU. Each green plate has a red one just
behind it, by 10⁻³ down to 10⁻⁷ of the distance, facing the camera and tilted by 20°. Boxes
sunk half way into a flat slab test surfaces that cross. `tools/scenes/check_depth_range.py`
takes the pictures and counts the pixels of whatever should be hidden (22 s; it needs a GPU, so
CI does not run it).

What it showed on an RTX 2080 Ti:

| | Found |
|---|---|
| Order in depth, 1 mm to 1 AU | right for gaps down to 3 × 10⁻⁷ of the distance (plates facing the camera): 0.3 nm at 1 mm, 45 km at 1 AU. At 10⁻⁷ a float can no longer tell |
| A near plane of 5 cm, 0.5 mm, 0.1 mm, 10 µm or 1 µm | the same precision at every distance; 5 cm hides whatever is nearer |
| Beside a large mesh | vertices jitter: 10 cm from the corner of a 20 km slab, the picture stood still and then jumped 6 pixels |

## Decisions

1. **Reverse-Z stays; no logarithmic depth, no second frustum.** Depth is near / distance, and
   a float is as precise, relative to its size, at 10⁻¹⁵ as at 1. That is what logarithmic
   depth is for. Logarithmic depth would have to be written per pixel, which turns off early
   depth tests. Several frusta would draw what crosses their borders twice.
2. **The near plane is 0.1 mm** instead of 5 cm. It only scales the depths, so it costs nothing
   far away.
3. **A mesh's vertices are placed about its middle, and the camera's offset is added last,** in
   two floats: the difference taken in doubles, and what it lost on being rounded. Beside a
   large mesh the two parts are large and nearly cancel, and floats subtract such numbers
   exactly, so a vertex keeps its place as the camera moves. One matrix from object to clip
   space, as before, rounds that offset together with everything else.
   - `mesh.slang` is compiled with `-fp-mode precise`, like the terrain's shader: the order of
     the sums is the point.
   - The matrix from the camera's world to clip space is the same for all, so it moved to the
     frame's data, and an instance shrank from 192 to 128 bytes.
   - Terrain, particles and debug lines had their own answers already (ADR 0035, 0034, 0015).
4. **For looking at small and large things:** `--eye X,Y,Z,TOX,TOY,TOZ`, `--near M` and
   `--no-debug-draw` in the sandbox, and the wheel slows the camera down to 1 mm/s.

## Checked

- The corner of the 20 km slab from 10 cm away, the camera sliding 0.25 mm at a time (1.5
  pixels): the edge was up to 4.5 pixels out before, and is within half a pixel now.
- `tests/render/test_mesh.cpp` does the shader's sums for meshes from 100 m to the size of the
  Sun: the error changes by under 0.01 pixel from one place of the camera to the next (0.1 at
  5 cm from a 10 km mesh).
- Ordinary scenes look the same: planet terrain, rings and the Sun, Earth and Moon to the
  pixel, the default scene as closely as two runs of the old build do. Frames stayed at the
  display's pace (4.2 to 4.5 ms) before and after, so a small difference in cost would not
  have shown.

## Consequences

- **Tilted surfaces need more room.** The GPU moves corners to a grid of 1/256 pixel, and a
  tilted surface's depth with them: allow 10⁻⁵ of the distance between nearly touching
  surfaces.
- **Huge triangles are still coarse.** Corners reach the GPU as floats, so a triangle's surface
  is off by some 10⁻⁸ of its size (up to 3 × 10⁻⁸), wherever the camera is: 10 cm or more for
  one of 20,000 km. Ground one can stand on has to be cut into patches, as terrain is.
- **A mesh's own vertices are floats** about its middle, so detail finer than some 10⁻⁷ of its
  size is lost, though it no longer moves.
