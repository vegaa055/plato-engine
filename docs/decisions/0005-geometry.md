# 0005: Geometry, depth and the camera

- **Status:** accepted
- **Date:** 2026-12-15

## Context

Phase 1.4 puts geometry on screen: vertex and index buffers filled through staging
uploads, a depth buffer, and a free-fly camera. The engine's precision rule (simulation in
doubles, GPU in camera-relative floats; ARCHITECTURE §5) and its target scale (a ship's
hull and a planet 20 000 km away in one view) shape most of the choices below.

## Decisions

1. **Reverse-Z with an infinite far plane, 32-bit float depth.** The depth buffer is
   `D32_SFLOAT`, cleared to 0, tested with `GREATER_OR_EQUAL`.
   `core::perspective_reverse_z` maps the near plane to depth 1 and infinity to 0
   (depth = near / distance). Floats are densest near 0, which is exactly where reverse-Z
   puts distant objects, so precision is roughly constant in relative terms all the way
   out. There is no far plane to tune. The near plane is 5 cm by default (0.1 mm since
   ADR 0036), and a box 20 km
   away still sorts correctly against its neighbours. The projection also flips y, so
   world +y is up on screen and the viewport stays a plain positive-height one.

2. **Counter-clockwise front faces, back faces culled.** Mesh data winds triangles
   counter-clockwise seen from outside (`MeshData`'s contract), as glTF does. With the
   y-flipped projection, Vulkan's `FRONT_FACE_COUNTER_CLOCKWISE` keeps exactly the faces
   that face the camera. A test projects a rotated, non-uniformly scaled box through the
   full chain and applies the Vulkan spec's signed-area rule to every triangle, so this
   is checked, not assumed.

3. **Positions reach the GPU camera-relative, transforms as push constants.** Per
   instance, the CPU subtracts the camera position from the instance position in
   double, then builds `projection * view_rotation * model` in float (128 bytes of push
   constants: the matrix, a normal matrix and a tint). The view matrix has no
   translation at all. An instance 1 AU from the origin, viewed from 10 m away, gets
   the same matrix as one at the origin (tested). Push constants are the simplest thing
   that works for hundreds of draws. Per-instance data moves to a storage buffer when
   draw counts need instancing (Phase 3).
   - *Amended 2026-12-16 (ADR 0014):* per-instance data now lives in a per-frame
     buffer read through its device address; each draw pushes 32 bytes (three
     addresses and an instance index).

4. **Staging uploads recorded into the frame.** `rhi::StagingUploader::upload` copies the
   bytes into a fresh mapped staging buffer straight away, so the caller's data can go.
   The next frame records the copies at the start of its command buffer, followed by one
   memory barrier that makes them visible to vertex input, shaders and later copies. The
   staging buffers go to the deletion queue, retired when that frame's timeline value
   completes. There is no separate transfer queue or upload fence: a mesh created
   between frames can be drawn in the very next frame, and the frame's own timeline
   tracks everything. A dedicated transfer queue is worth its complexity only for
   streaming large assets (Phase 3).

5. **Meshes are plain data plus a handle.** `render::MeshData` (interleaved
   position/normal/colour vertices, 32-bit indices) is what generators and future
   loaders produce. `Renderer::create_mesh` uploads it and returns a generational
   `MeshHandle` from a `SlotMap`. `destroy_mesh` makes the handle stale at once, while
   the buffers wait in the deletion queue until submitted frames are done with them.
   Instances of a destroyed mesh are skipped, never a crash. A frame's draw list is a
   span of `MeshInstance` in `FrameView`: the renderer still only reads what it is given.

6. **One depth buffer, recreated with the swapchain.** Frames in flight run in order on
   one queue and each clears depth at the start, so they can share one image. A barrier
   at the start of each frame waits for the previous frame's depth writes. On a resize
   the old image goes to the deletion queue, like the swapchain's.

7. **The sky is at infinity.** The background now depends only on where the camera
   looks, never on where it is. The shader turns each pixel into a view direction, picks
   a cube face, and puts at most one star in each cell of three grids of different
   sizes; a band of 3D noise is the nebula. This replaces the 2D parallax layers of ADR
   0004 decision 7. Real stars do not move when a ship flies past them, and a 3D camera
   that can turn needs a sky that turns with it. Only directions reach the GPU (unit
   vectors scaled by the field of view), so the precision question disappears.

8. **A free-fly camera with a level horizon.** `render::Camera` is a double-precision
   position, an orientation, a field of view and a near plane. `FreeFlyController` keeps
   yaw and pitch (clamped to ±89°) about a fixed world up, so the horizon never rolls.
   It takes a device-free `Controls` value: the sandbox maps the mouse, keys and gamepad
   onto it. The camera moves in real time, so it flies while the simulation is paused.

9. **`ShaderPipeline` owns the rebuild rules.** Each pass holds one: a shader name, its
   vertex layout and depth state, and the C++ push-constant size it must match. It
   rebuilds when the shader is hot-reloaded or the swapchain format changes, retires the
   old pipeline through the deletion queue, and keeps the old one if the new one fails.
   `rhi::check_vertex_layout` rejects a layout that is missing an attribute the shader
   reads, or gives it the wrong format.

## Results

- **Sandbox scene:** a spinning cube (orientation integrated from an angular velocity,
  slerped for display), 214 boxes, a 2 km box 20 km away, and the ship. That is
  217 draws and 2604 triangles a frame. The three meshes upload 3024 bytes.
- **Resize stress, under validation with synchronization checks:** 1200 frames, 225
  swapchain rebuilds (each with a new depth buffer), 37 minimize/restore cycles and 17
  vsync toggles. Validation reported 0 errors and 0 warnings. The run takes about 100 s
  real time. Window resizes and minimize/restore animations dominate: it takes 77 s even
  with validation off.
- **Tests:** a GPU round trip (upload → GPU-only buffer → readback, byte-exact), depth
  image creation, vertex-layout checks against reflection, the projection's depth and y
  mapping, the camera controller, box winding against normals, and the front-face rule
  above.
