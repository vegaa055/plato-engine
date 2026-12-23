# 0041: The scene is drawn as light, and the sky lights it

- **Status:** accepted
- **Date:** 2026-12-23

## Context

The scene was drawn straight into the window's 8-bit image. Whatever was brighter than white was
cut off, so the sun's disc was as bright as a sheet of paper, and nothing could glow or be exposed
for. Metals had nothing to reflect but a flat ambient colour, and rough ones were too dark.
Phase 7.4 (atmospheres, plumes, nebulae) needs all of this first.

## Decisions

1. **The scene goes into a 16-bit float image** (`Light`), which belongs to the render graph. A
   last pass, `Film`, makes the picture from it: bloom, exposure, tone curve, fade, dither. Only
   that pass, the debug lines and the overlay draw in the window's own format.
2. **The settings are data:** `film` in `plato.Environment`, beside `lighting` and `sky`, and
   `render::Film` in the `FrameView`.
3. **The default tone curve leaves colours alone.** `neutral` is the shoulder of Khronos' PBR
   Neutral: what is below 0.76 stays as it is and only what is above is eased towards white. Its
   toe is left out, because it takes light from the darkest parts, and space is mostly those.
   `aces`, `agx` and `none` can be chosen instead.
4. **Exposure is fixed unless asked for.** At 0 stops a white surface facing a sun of colour 1 is
   just white, so existing scenes look as they did. `automatic` follows the picture:
   - A copy of the picture some 45 lines high goes back to the CPU, and is read once the GPU has
     finished that frame. So it never waits, and all the choosing is plain C++ with unit tests.
   - Pixels count by their light, so a planet counts and the black around it does not. The
     brightest 1 in 250 count as at most eight times the next: a sun in view darkens the picture,
     a distant one hardly does.
   - It brightens by two stops at most, unless told otherwise, so night stays night.
5. **Bloom is a chain of images,** each half the size of the one before, blended back up. It takes
   a share of all the light (4%) rather than what is above some limit, so nothing pops as it gets
   brighter. The first step weighs bright pixels down, or glints would flicker.
6. **The sky lights the scene.** Whenever the sky's cube map is baked, it is also blurred: five
   mips from mirror to fully rough, and one for matte surfaces. The deep-space colour is added in
   the shader, since it may change every frame. The sun is not in the cube map, so it is not
   counted twice. `lighting.sky_light` scales it.
7. **PBR materials give back what they get.** A plain GGX loses the light that bounces more than
   once between the facets: a rough white metal gave back 47% of it. That light is now added
   back (Fdez-Agüera's method), for the sky and, by a simpler factor, for the sun.
8. **Debug lines are drawn onto the finished picture,** against the scene's depth. Their colours
   mean something, so exposure and tone curves must not change them.
9. **What every lit pipeline reads is one descriptor set** (`LitSet`: the shadow map and the sky's
   light). The images that belong to the graph get sets from a pool per frame in flight, which is
   emptied when the frame comes round again.

## Tested

- `tools/scenes/check_materials.py`: twelve white spheres, metal and plastic from smooth to rough,
  and a matte one, in a room of one brightness. Each gives back 1.000 of the light on average, and
  no spot is off by more than 0.8%, which is one step of the 8-bit picture. With the added light
  taken out again, the check fails.
- Unit tests for the meter (black surroundings, a sun, NaN and infinity), for how exposure follows,
  and for the settings' limits.
- Before and after, from 13 views: the scenes keep their look. Shadow sides now have the sky's
  colour, and bright things a little glow.
- Validation, with synchronisation, reports nothing with 1, 2 and 4 frames in flight, while the
  window is resized, while pictures are taken, and with automatic exposure. The new shaders reload
  while the sandbox runs.
- `check_depth_range.py` and `check_tour_jitter.py` pass. The second takes its picture of the still
  cockpit with `--no-bloom`: the light of the ground rushing by falls on the panel otherwise.

## Measured

Release, RTX 2080 Ti, 1280 × 720, the sandbox's own scene. The GPU changes its clock from run to
run, so only runs at the same clock are compared: a frame takes 0.41 ms where it took 0.31, or
about 1.4 ms where it took 1.0. Bloom is 0.08 ms of the 0.41 and the film pass 0.02. The CPU takes
1.6 ms a frame before and after.

## Consequences

- **Whatever is drawn in the scene may be brighter than 1**, and should be if it is.
  `sky.sun_brightness` is 60 where the real sun is 46,000: that would be bloom and nothing else.
- **The sky's light reaches everywhere.** Nothing blocks it: not the hull around a cockpit, nor the
  ground beneath a lander. Ambient occlusion would.
- **Only the sky is reflected,** not other things in the scene.
- **Changing the nebula costs more than before,** since its light is made again too. Changing the
  deep-space colour is still free.
- **Comparing pictures by the pixel** needs `--no-bloom` if anything in them moves.
