# 0045: Traced shadows and reflections, and voxels as octrees

- **Status:** accepted
- **Date:** 2026-12-23

## Context

The sun's shadows come from a map of four cascades (ADR 0017), which has a reach and a resolution.
Smooth surfaces mirror only the sky (ADR 0041), so a polished hull never shows the asteroid next to
it. Voxel bodies are drawn as greedy meshes (ADR 0016), one for each chunk. Phase 7.6 was optional: rays where
the GPU can trace them (`VK_KHR_ray_query`), and voxels drawn from a sparse octree.

## Decisions

### Rays

1. **All of it is off by default,** and a view asks for it (`FrameView::rays`). A GPU without ray
   queries draws the shadow map and the sky as before; `Renderer::traces_rays` tells which it is.
   `DeviceDesc::ray_query = false` makes any GPU one of those, for tests.
2. **Ray queries in the fragment shaders, not a ray tracing pipeline.** The picture is still drawn as
   before; only the question "is the sun visible from here?" and "what is mirrored here?" have another
   answer. No shader binding table, and no second way to draw materials.
3. **Shaders that trace are files of their own** (`mesh_rays.slang` and so on), which import the plain
   ones. A GPU without ray queries must not be given their instructions.
4. **Each mesh gets an acceleration structure when rays first need it,** of its triangles in full
   detail, kept until the mesh goes or nothing traces rays. A mesh that joints move gets a new one
   from its moved vertices every frame. One structure of all instances is built every frame, relative
   to the camera, and includes what is outside of the view.
5. **Shadow rays cover the sun's disc,** four for each pixel, so shadows are softer the further away
   what casts them is. With them, the cascades are not drawn at all.
6. **Reflections have one bounce.** What they show is lit by the sun, with its shadow, and by the sky,
   but mirrors only the sky. Surfaces rougher than 0.6 are not asked about. The four
   pixels that are shaded together share what their rays find, so there is less grain for the
   same number of rays.
7. **The same pixel has the same rays every frame.** Nothing flickers, and pictures can be compared.
   There is no denoiser.
8. **Meshes are drawn twice while rays are traced:** first only their depth, then their light. Otherwise
   hidden pixels trace rays too. This took the pass from 4.7 ms to 2.7, and changed no pixel.

### Octrees

9. **An octree is an array of 8-byte nodes** (`geometry::Octree`): which octants hold something,
   where the first child is, and a colour. Empty space and solid blocks of one colour are single nodes.
10. **Each pixel goes through the tree by itself** (`voxels.slang`), inside of the box it is drawn as,
    and writes its depth. It stops at what is no larger than a pixel, so the tree is its own level of
    detail. Ray queries meet the same box and go on with the same function.
11. **Only what can be seen has a colour that counts.** The inside of a body becomes a few large nodes,
    whatever it is made of. Nodes that are not solid have the average of their voxels' open sides.
12. **An edit makes only the chunks it changed again** (`voxel::OctreeBuilder`), on the job system, and
    puts the parts together. The result is the same, node for node, as if all had been made anew.
13. **Voxel bodies are still drawn as meshes by default.** Close up, meshes are faster (see below).
    Octrees are for bodies that change a lot, take too much memory as meshes, or are far away.

## Tested

- With rays and octrees off, 26 pictures of the older scenes are the same in every pixel as before.
- Rays through octrees made of random lumps meet the same voxels as `VoxelVolume::raycast` does, 20,000
  of them; 25 edits in a row give the same nodes as a new tree.
- On the GPU: shadows by rays fall where those of the map do, for scaled, mirrored and jointed
  meshes; a mirror shows a mesh and an octree where they should be; an octree and the mesh of the same
  voxels differ in 155 of 11,968 pixels with the shadow map, and in 3 with rays.
- Validation reports nothing with 1, 2 and 3 frames in flight, while the window is resized, while
  asteroids are carved, while rays and octrees are switched on and off, and while the shaders are edited.

## Measured

Release, RTX 2080 Ti, 1280 × 720, the whole GPU frame in ms. The GPU lowers its clock when it has little
to do, so the first column is too high by up to a factor of two.

| | Shadow map | Rays: shadows | Rays: shadows, reflections |
|---|---|---|---|
| Voxel asteroid close up, meshes | 0.86 | 2.82 | 3.15 |
| Voxel asteroid close up, octrees | 1.49 | 2.33 | 2.67 |
| The explorer in orbit (ADR 0044) | 0.68 | 0.93 | 1.43 |

- **The structure of all instances** takes 0.3 to 0.4 ms of that, every frame.
- **Memory:** three voxel bodies are 9.2 MB as 48 meshes and 0.57 MB as octrees. Acceleration
  structures take 8 MB in the default scene (1 MB with octrees) and 32 MB for the explorer.
- **Making:** an octree takes 1.5 to 3 ms from nothing and about 0.55 ms after an edit. One chunk's
  mesh takes 3.4 ms.

## Consequences

- **Terrain is not in the way of rays,** and neither are additive materials, air, rings or plumes. A
  mountain casts no traced shadow, and mirrors do not show the ground. Terrain does receive them.
- **Grain can be seen** in wide penumbras and in rough reflections. More rays help
  (`shadow_samples`, `reflection_samples`); a denoiser would need motion vectors and a history.
- **Structures are not compacted,** which would save memory for meshes that stay.
- **An octree's material has no textures,** as voxels have no texture coordinates, and it is never
  additive.
- **An octree is at most 65,536 voxels a side.** Parts of a volume that are further apart are refused.
- **The device must have** `shaderDemoteToHelperInvocation`, part of Vulkan 1.3's core. Ray queries stay
  optional.
