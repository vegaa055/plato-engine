# 0015: Debug draw

- **Status:** accepted
- **Date:** 2026-12-16

## Context

Phase 3.3 adds the drawing everything after it will be checked with: lines, arrows,
spheres, grids, orbit trails, velocity and force vectors. The simulation is about to
become N-body (phase 4); being able to see a velocity, an acceleration and the path a
body has taken is how its bugs will be found. Positions are world-space doubles and the
renderer draws camera-relative floats (ADR 0005); debug lines must hold up as well a
light-second from the origin as next to it.

## Decisions

1. **Immediate mode (`render::DebugDraw`).** Shapes are added each frame (`line`,
   `polyline`, `arrow`, `vector`, `circle`, `sphere`, `box`, `axes`, `grid`, `trail`) and
   forgotten once the frame is drawn. Nothing is retained, so nothing goes stale: a
   system that stops drawing stops showing. Every shape becomes lines with a colour at
   each end; there are no filled shapes yet.
2. **World-space doubles in, camera-relative floats out.** Shapes keep their ends in
   `dvec3`. The renderer subtracts the camera position in double when it writes the
   frame's vertices, so a line near a camera an astronomical unit out is exact to the
   float's precision at its distance from the camera, not from the origin (tested).
3. **Two depth modes (`DepthTest::On` and `Off`).** Tested lines are hidden behind
   surfaces but do not write depth, so lines never hide each other or later meshes.
   `Off` lines are drawn last, over everything: for selections and anything that must
   not be lost behind a planet.
4. **One buffer, read through a pointer.** As with meshes (ADR 0014), the vertices
   (16 bytes: a float3 and RGBA8) go into a per-frame-slot upload buffer, grown when
   needed; the vertex shader (`debug.slang`) reads them through a buffer device address
   indexed by `SV_VertexID` plus a first-vertex offset in the push constants (80 bytes:
   clip-from-world without translation, the pointer, the offset). Two line-list
   pipelines (tested and over everything), premultiplied alpha, one draw each. Lines
   are one pixel wide: wide lines are an optional Vulkan feature, and screen-space
   quads can come when they are needed.
5. **Trails are kept by whoever moves (`render::Trail`).** A ring buffer of the last N
   positions, adding a point only once it is `min_spacing` from the newest, so a trail
   covers the same distance at any tick or frame rate and a resting body adds nothing.
   `DebugDraw::trail` draws it with alpha rising from 0 at the oldest point.
6. **Shared colours (`debug_colors`).** x/y/z red/green/blue, velocity green,
   acceleration orange, force red, trails blue, bounds yellow: the same quantity looks
   the same in every view.

## Consequences

- The sandbox has a `DebugDraw` resource that systems draw into during Extract (the
  "Debug shapes" system declares `write_resource<DebugDraw>`); "Draw" hands it to the
  renderer and clears it. A `DebugView` resource holds the switches (F3 and the stats
  panel): a grid around the ship, its velocity (where it will be in a second) and
  acceleration, trails for entities with `sandbox.Traced` (the ship, the spinning moon
  and its satellite), bounding spheres, axes, and an over-everything outline of the
  inspector's selection.
- The stats panel counts debug lines; the GPU timings show a "Debug lines" pass.
- `DebugDraw` is not thread-safe: systems that draw declare write access to it and so
  run one at a time. Per-thread lists merged before drawing can come if drawing ever
  shows up in profiles.
- Vertices are written every frame (32 bytes a line): 10 000 lines are 320 KB a frame.
- MinGW objects now use `-Wa,-mbig-obj` (MSVC `/bigobj`): the sandbox's scene, with its
  systems and reflected types, passed the default 32 768 sections in Debug.
