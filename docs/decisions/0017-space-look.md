# 0017: Space look

- **Status:** accepted
- **Date:** 2026-12-18

## Context

Phase 3.5 gives the scenes their look: a directional "sun" light, a shadow map, a
procedural starfield drawn as point sprites, and a skybox. It completes Milestone 3:
a low-poly asteroid field around a carvable voxel asteroid, lit by a sun, against a
starfield. Until now the light was a hard-coded direction in `FrameView` and the
background a fullscreen pass of noise evaluated every pixel, every frame. Scenes run
from centimetres (a voxel) to tens of kilometres (the moon), the camera can be far
from the origin, and later phases (planets, N-body systems) will light from real suns.

## Decisions

1. **The look is data: `plato.Environment@1` (`render::EnvironmentDef`).** One
   definition holds the `Lighting` (sun direction and colour, fill, ambient, and
   `Shadows`: distance, cascades, split, caster reach, softness, bias) and the `Sky`
   (background, nebula colour, strength and scale, the galactic band's pole and width,
   the stars' seed, count, share in the band, brightness and size, the sun's apparent
   diameter and glow). `validate()` bounds each value. A scene names its environment
   from a component (`sandbox.Environment` in the sandbox); an edit in the file or in
   the inspector is a hot reload like any other definition. `FrameView` carries
   `lighting` and `sky` by value each frame.
2. **Cascaded shadow maps: 4 cascades in one D32 array.** The shadow distance (200 m
   in the sandbox) is split into slices, part even, part logarithmic (`split`); the
   logarithmic part starts at 1% of the distance, not at the 5 cm near plane, so the
   first cascade is not a few centimetres deep. Each cascade is the bounding sphere of
   its slice of the view frustum, seen orthographically from the sun
   (`fit_cascades`): a sphere is the same size however the camera turns, and its
   centre is snapped to whole texels in absolute light space, computed in double
   precision and only then made camera-relative, so texels stay put on the world as
   the camera moves (no shimmering edges), even millions of metres from the origin.
   Depth is reverse-Z like the main view, and reaches `caster_reach` (1 km) past the
   sphere towards the sun so casters outside the slice still cast into it.
3. **Casters are culled per cascade, on the CPU.** Each opaque instance with
   `cast_shadows` is tested against each cascade's box by its bounding sphere
   (`GpuMesh::radius`, from the mesh's vertices); the shadow pass draws the survivors
   with a depth-only pipeline (`vs_shadow` in `mesh.slang`, position only, slope-scaled
   depth bias, no culling, so thin and open meshes still cast). Transparent and additive
   materials do not cast.
4. **Shadows are read through a comparison sampler and a descriptor set.** Until now
   everything reached shaders through device addresses; an image needs a descriptor.
   `rhi::Sampler`, `DescriptorSetLayout`, `DescriptorPool` and `write_image` are the
   minimum for that. The shadow pass owns a set (binding 0: `Sampler2DArrayShadow`,
   clamp-to-border so outside the map is lit), written once; pipelines still get their
   layouts from reflection, and Vulkan's rule that identically defined set layouts are
   compatible lets the pass's set bind to them. The lit fragment shaders pick the
   first cascade that holds the point (with a margin for the filter), offset the point
   along its normal by a texel, take a 3 x 3 percentage-closer filter, and fade the
   shadow out over the last 10% of the distance. `show_cascades` tints each cascade.
5. **A baked sky cube, with the sun drawn analytically.** The nebula and the milky
   way's glow are fBm noise around the galactic band, baked into a 512² RGBA16F cube
   map (`sky_bake.slang`, a face per draw) when their settings change: once at start-up,
   not every pixel every frame. The background pass samples the cube in the view's
   direction and draws the sun's disc on top, from the light's direction and colour:
   its angle from the sun as `2 asin(|d - s| / 2)` (exact for tiny angles in float, where
   `acos` of a dot product is not), limb-darkened, with a glow. The disc is not in the
   cube, so it stays sharp at any resolution and moves with the light.
6. **Stars are generated points drawn as sprites, not texels.** `generate_starfield`
   makes the stars from a seed: magnitudes from -1.5 to 6.5 with the sky's statistics
   (about three times as many each magnitude fainter), a temperature (mostly cool, 10%
   hot) turned into a black body's colour and softened toward white, and a share of
   the stars crowded around the galactic band. They are uploaded as 32-byte records
   and drawn with vertex pulling, six vertices a star, at infinity (`clip = M (dir, 0)`):
   a Gaussian sized from the star's flux, with additive blending. Quads, not Vulkan
   points, because point sizes are capped and not antialiased on every GPU. A star
   is never much smaller than a pixel and its peak is capped, so the field does not
   shimmer as the camera turns.
7. **Frames can be read back (`Renderer::request_capture`).** The swapchain image is
   made copyable when the surface allows it; a requested frame is copied into a
   readback buffer and returned by `take_capture()` once its slot comes round, as
   8-bit RGBA whatever the swapchain's channel order. The sandbox saves it as a PNG
   (F12, or `--screenshot FILE` near the end of a `--frames` run), which is also how
   the look is checked without a person at the screen.

## Consequences

- The sandbox's environment (`assets/sandbox/environment.env.json`) lights the scene
  from a warm sun with four 2048² cascades over 200 m, against 14 000 stars, a violet
  nebula and the galactic band. In the sandbox's view the shadow pass draws about 570
  caster draws (256 instances, culled per cascade) in about 0.55 ms of GPU time on an
  RTX 2080 Ti in Release, of a 0.9 ms frame; the sky (cube sample, sun and stars) is
  under 0.1 ms. With vsync on the GPU clocks down and every pass reads about three
  times slower. The stats
  panel switches shadows and the cascade tint, and shows the cascade, caster and star
  counts and how often the sky was baked.
- Beyond the shadow distance nothing is shadowed: the 2 km moon 20 km away casts and
  receives no shadows. Larger distances spread the same texels thinner; planet-scale
  shadowing (eclipses, terrain at kilometres) needs its own approach later.
- Shadows are recorded every frame for every cascade. Caching the far cascades, or
  updating them every other frame, is the next step if the pass ever shows in a
  profile.
- Shadows are only from the sun: point lights, and the moons shading each other with
  the planet's light, belong to the later lighting work.
- The vertex inputs a pipeline checks are now the vertex entry point's own (each
  `ShaderEntryPoint` lists them), not the whole module's: `mesh.slang` has two vertex
  shaders that read different inputs.
- The old background pass (noise per pixel, per frame) is gone; `FrameView` lost
  `time`, `background_color` and `nebula_tint`, which live in `Sky` now.
