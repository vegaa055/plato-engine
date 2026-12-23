# 0043: Air, rings, eclipses, nebulae and plumes

- **Status:** accepted
- **Date:** 2026-12-23

## Context

Everything drawn so far was a surface, and the sun's light reached all of it: horizons were hard and
black (ADR 0035), a moon behind its planet shone, and thrusters drew a line. Milestone 7 wants a
planet with an atmosphere and rings.

## Decisions

1. **A `SpaceView` in the `FrameView` says what is around:** the sun as a ball, the balls that can
   come before it, and atmospheres, rings, nebulae and plumes. The four are definitions
   (`plato.Atmosphere`, `plato.Rings`, `plato.Nebula`, `plato.Plume`), so they are files that reload.
2. **One function answers how much sunlight reaches a point** (`sunlight_at` in `lib/space.slang`).
   Meshes, terrain, air, rings and particles all ask it:
   - past a planet or moon: the uncovered part of the sun's disc, so shadows have their real umbra and
     penumbra at every distance. There is no shadow map and no special case for eclipses;
   - through air: a table, so the light reddens towards sunset;
   - through rings: how deep they are where the light crosses them, blurred by the sun's size.
3. **Air is worked out from its physics:** molecules, dust and an absorbing layer, each thinning with
   height. Light scattered once is added up along each view ray in 20 steps. What is scattered more
   often, and the sky's light on the ground, come from small tables. The CPU makes these when a planet
   is first seen.
4. **The CPU has a twin of the air shader** (`render::Air`). Tests hold it against known facts, and the
   shader against it. It can also tell the simulation what the sky looks like.
5. **Rings are a sheet, not a mesh:** a table of colour and depth by distance, with a mip chain, met by
   the view ray in the same shader as the planet's air. So the order of the two is right in each pixel.
   Rings of particles (ADR 0034) can ask for the planet's shadow (`sunlit`).
6. **A nebula is a volume of 128³ texels** that two compute passes make once per definition: where dust
   and gas are, then what light reaches each texel from the nebula's stars. Each frame only marches
   through it.
7. **Plumes are worked out in the shader** from the throttle and the air's pressure: wide in a vacuum,
   narrow with shock knots in air. A thruster names its plume; without one it gets one that suits its
   thrust.
8. **They are drawn after what is opaque, as far as its depth goes, and before what is transparent.**
   Each planet's air and rings, and each nebula, covers only its own part of the picture, the furthest
   first. Air dims red, green and blue differently, which takes a blend with two outputs
   (`rhi::BlendMode::Filter`).
9. **What is not there costs nothing and changes nothing.** Without a `SpaceView` the passes are the
   same as before.

## Tested

- **With the effects off the picture is the same in every pixel** as before this change, from 13 views,
  two frames each (`--no-effects`).
- **Air:** the shader is within 0.00001 of the CPU's from near the ground, from low orbit and from afar.
  Straight up, 93% of red and 76% of blue light comes through. The sky gives level ground 9% as much
  light as the sun does (50° up). Air that swallows nothing gives back no more than it gets.
- **Eclipses:** with JPL's ephemeris, the eclipse of 21 August 2017 is total in Kentucky and covers 71%
  in New York. In the sandbox the umbra of 12 August 2026 falls at 65.2° N 25.2° W, and the Moon is
  half in the Earth's shadow at 10:30 UTC on 3 March 2026 and all in it at 11:33.
- The covered part of the sun agrees with counting points of its disc, for 40 pairs of sizes.
- On the GPU: rings let through what their depth says and darken behind a moon; a nebula is finite and
  hides behind nearer things; so does a plume.
- Validation, with synchronisation, reports nothing with 1, 2 and 4 frames in flight, while the window
  is resized, without culling, and while the four shaders are reloaded.

## Measured

Release, RTX 2080 Ti, 1280 × 720.

| | GPU, ms |
|---|---|
| Air over the whole picture (on the ground) | 0.68 |
| Inside a nebula | 0.62 |
| The lander's plumes | 0.20 |

- This cost goes with the number of pixels they cover. Larger pictures were not measured.
- 20 steps are off by 0.0002 on average and 0.004 at most, where white in the sun is 1. 32 steps are off
  by half that and took 0.99 ms.
- The tables of a planet's air take about 20 ms of CPU time, on up to 8 threads, when it is first seen.

## Consequences

- **`discard` does not end a shader** in SPIR-V 1.6; it only marks the pixel. A loop whose length came
  from what was then the root of a negative number took the GPU down. Shaders with loops return
  "nothing" instead.
- **Two nebulae, or a planet inside a nebula, are drawn one over the other,** not mixed.
- **What is transparent is drawn over the air,** so glass far off in the haze is not hazed.
- **Limits:** 4 atmospheres, 4 sets of rings, 4 nebulae, 16 balls and 512 plumes at once; those that
  look largest are taken (of plumes, the first).
- **An eclipsed Moon is redder than it should be.** The Earth's file lets 3% of red light into its
  shadow, where the real share is about a hundred thousandth, too dark for the film to show beside
  sunlit things.
- **There are no clouds.** The Earth of the real solar system is a plain ball under its air.
- **Planets are taken to be round:** the flattening of Saturn's shadow is missing.
