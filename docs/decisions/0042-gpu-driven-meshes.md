# 0042: The GPU chooses which parts of meshes are drawn

- **Status:** accepted
- **Date:** 2026-12-23

## Context

The CPU made one draw per mesh instance, with its own vertex and index buffer bound, and drew all of
each: what was behind the camera, behind an asteroid, or facing away. Shadow casters were chosen on
the CPU by a sphere per instance. Twenty thousand rocks were 20,000 draws of 6.4 million triangles,
wherever one looked. Phase 7.5 brings meshes with many more triangles.

## Decisions

1. **All meshes live in a few large buffers** (`rhi::BufferHeap`, pages of 32 MiB). A mesh is one
   piece: vertices, meshlets, indices. Only the page's index buffer is bound. Shaders find
   instances, materials, meshes and vertices by address, so a draw needs nothing but its instance's
   number.
2. **Meshes are split into meshlets** of up to 256 triangles (`geometry::build_meshlets`, by
   meshoptimizer), each with a sphere and a cone of the directions it faces. The triangles are the
   same ones in another order, and a meshlet is a range of the index buffer. A mesh of up to 256
   triangles is one meshlet and keeps its order.
3. **A compute shader asks about every meshlet** (`cull.slang`): is it outside the view, does all of
   it face away, is it behind something? For each shadow cascade it asks only the first.
4. **What is hidden is decided in two passes,** so that nothing is ever missing:
   - The first asks the last frame's depth pyramid, from where the camera was then. What seems
     visible is drawn; what seems hidden is put aside.
   - A new pyramid is made from the depth of that. The second pass asks it about what was put aside,
     and about blended meshes, and the rest is drawn.
5. **The pyramid keeps the farthest depth** of ever larger squares. Its first level has sides that are
   powers of two, so each texel covers whole pixels, and four reads answer for a meshlet of any size.
6. **Draws are written without gaps and in a fixed order.** Three steps: a bit for each meshlet that is
   seen, a running count, then the draws (`vkCmdDrawIndexedIndirectCount`). Gaps cost more than the
   two extra steps (see Measured). The fixed order decides which of two surfaces in the same place
   wins, so the picture does not depend on how the GPU's threads ran.
7. **Ordinary indexed draws, no mesh shaders.** They run on every GPU that Plato supports. The
   meshlets are what mesh shaders would need, should they ever pay.
8. **No table of textures yet.** Materials have no textures and vertices no texture coordinates until
   Phase 7.5, which can add a table then. The one array of images that shaders index by a number is
   the pyramid's levels.
9. **The CPU still writes every instance every frame.** Positions are relative to the camera, and are
   subtracted in double precision (ADR 0036), which the GPU cannot do as well.

`Culling` in the `FrameView` turns off each of the three questions; the sandbox has switches for them
in the stats panel, and `--no-culling`.

## Tested

- **The picture is the same in every pixel** as before this change, from 13 views, two frames each.
  So are 200 frames of moving tours (10 stretches of 20) drawn with culling and without it.
- A unit test draws 1,500 balls and boxes round a wall on the GPU, some mirrored, two-sided or
  blended, while the camera turns by 20 degrees a frame. With each kind of culling alone and with all
  of them, every pixel is that of the picture without. Three faults put into the shader on purpose,
  one for each question, each make it fail.
- Unit tests: meshlets have the mesh's triangles, their spheres hold them and their cones never hide a
  front face; the view's planes agree with the projection; the lists of draws; the heap.
- Validation, with synchronisation, reports nothing with 1, 2 and 4 frames in flight, while the window
  is resized, while a tour is recorded, without culling, and while the three shaders are reloaded.

## Measured

Release, RTX 2080 Ti, 1280 × 720. The GPU changes its clock from run to run; the first table is of runs
in which the unchanged passes took the same time.

| Sandbox's own scene (838 instances), GPU ms | Before | After |
|---|---|---|
| Culling and depth pyramid | – | 0.09 |
| Shadows | 0.13 | 0.15 |
| Meshes | 0.09 | 0.08 |
| Whole frame | 0.39 | 0.50 |

| 20,060 rocks | Before | After |
|---|---|---|
| Draw calls for the camera | 20,060 | 4 |
| Triangles drawn | 6.4 million | 1.5 million |
| GPU, average, ms | 2.6 | 2.2 |
| Whole frame, average, ms | 8.9 | 7.8 |

The rocks' runs were not all at the same clock; the "after" ones were mostly at a lower one, so the
gain is at least this.

- **A small scene pays about 0.1 ms** for asking and has little to leave out. It pays off with many
  instances or many triangles.
- With gaps left between the draws, the same rocks took 0.6 ms of culling and 1.1 ms of shadows; without
  them 0.25 and 0.6.
- The CPU takes the same time per frame in the sandbox's own scene (2.2 ms over all threads).
- Splitting takes 0.6 to 0.9 ms per 1,000 triangles. A voxel chunk is split by the job that meshes it,
  which now takes 3.6 ms where it took 1.7.

## Consequences

- **Large meshes should be split before they are loaded.** `Renderer::create_mesh` does it on the
  calling thread unless it is given the meshlets: 80,000 triangles take about 50 to 75 ms. The cooker
  should store them with the mesh (Phase 7.5).
- **The device must have** `multiDrawIndirect`, `drawIndirectFirstInstance`, `drawIndirectCount` and
  dynamic indexing of storage images. Every desktop GPU with Vulkan 1.3 is expected to.
- **What is counted is known a frame or more later,** when the GPU's counts have come back.
- **Levels of detail fit in:** the shader that chooses meshlets can choose among levels too.
- **Terrain is not part of this.** Its quadtree chooses its patches on the CPU (ADR 0035). It is in the
  pyramid, though, so it hides meshes behind it.
- **Casters are not asked whether they are hidden** from the sun; that would take a pyramid for each
  cascade.
