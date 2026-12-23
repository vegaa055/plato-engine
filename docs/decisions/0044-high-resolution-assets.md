# 0044: Textures, levels of detail and moving meshes

- **Status:** accepted
- **Date:** 2026-12-23

## Context

Meshes had one colour per vertex and one level of detail, and could not bend or move within
themselves. Meshlets were made when a mesh was loaded (ADR 0042), on the thread that loaded it.
Phase 7.5 is what a high-resolution ship needs: textures, less detail far away, animation, and all of
it made ready by the cooker.

## Decisions

### Textures

1. **A texture is a definition** (`plato.Texture`, module `texture`): a PNG or JPEG file and what is in
   it, `color`, `normal` or `data`. What is in it decides how it is made smaller (colours are averaged
   as light, normals are made unit length again) and how it is stored.
2. **The cooker writes KTX2 files with UASTC blocks,** by Basis Universal. No desktop GPU reads those,
   but they become BC7 (BC5 for normals) quickly when loaded, or plain RGBA for a GPU without either.
   One file serves all.
3. **Basis Universal v2_50, pinned, replaces the planned stb_image and KTX-Software.** It encodes, reads
   KTX2, transcodes, and reads PNG and JPEG. Its repository is 315 MB of mostly test pictures, so
   the build fetches only the four folders it needs (13 MB), once for all configurations.
4. **All textures are in one table** (`rhi::TextureTable`, 4096 entries): a descriptor set with an array
   that shaders index by a number, which materials hold. Nothing is bound between draws, so the GPU
   can still write them (ADR 0042).
5. **Materials name up to four textures:** base colour, normal, surface (glTF's occlusion, roughness,
   metallic) and emissive. Each multiplies the material's own number. Vertices have one pair of
   texture coordinates and no tangents: the shader works out the tangent frame from how the
   coordinates change across the picture.

### Levels of detail

6. **Each level has about half the triangles of the one before** and uses the same vertices
   (`geometry::build_detail`, by meshoptimizer), so a level costs only indices and meshlets. Each knows
   how far it is from the full mesh. The cooker makes them, with the meshlets, and stores both in the
   `.pmesh` file (version 2).
7. **The CPU chooses a level for each instance:** the coarsest whose error covers no more than one
   pixel (`detail_pixels`). It writes each instance every frame anyway. Shadows use the same level.

### Animation

8. **A rig is a tree of joints and the clips that move them** (`geometry/skeleton.hpp`), with glTF's
   three interpolations. It is cooked into the mesh's file. `"animated": true` in a
   `plato.ImportedMesh` asks for it. Parts that an animated node carries, without a skin, get a joint
   of their own, so a hinge needs no skin.
9. **A compute shader moves the vertices once a frame,** before culling (`skin.slang`). It writes
   ordinary vertices, and meshlets with new spheres, into a buffer. Culling, shadows and drawing read
   those as they read any mesh, and know nothing of joints. Cones are not asked about: they do not
   hold once a mesh bends.
10. **A pose depends only on simulated time** (`sandbox.Animated`: clip, speed, start). It holds under
    pause and time warp, and nothing about it needs saving.

## Tested

- With `--no-lods`, 26 pictures of the older scenes are the same in every pixel as before this phase.
  With levels on, they are too.
- Unit tests: how pictures are made smaller; every cooked level against its picture (the largest is off
  by less than 1.5 of 255 on average); levels, tracks and joints; imports of a skinned mesh and of a
  hinge; files cut short or with bytes changed, which must be refused or be whole.
- On the GPU: textures, levels and jointed meshes are drawn where they should be, and culling still
  changes no pixel.
- Validation reports nothing with 1, 2 and 4 frames in flight, while the window is resized, and while
  shaders, textures, materials and meshes are edited.

## Measured

Release, RTX 2080 Ti, 1280 × 720, the explorer (457,000 triangles) over the ringed planet.

| 40 m from the ship | One level | Levels |
|---|---|---|
| Triangles drawn | 386,000 | 71,000 |
| GPU, average, ms | 1.34 | 0.65 |
| GPU, 99% of frames under, ms | 2.12 | 0.67 |

- **From 6 m away** the GPU takes 1.3 ms. The time between frames is 4.2 ms on average, under 4.6 ms for
  99% of them; the program itself needs about 1 ms of that.
- Moving the boom's vertices takes 0.16 to 0.29 ms. Reading the joints from the GPU's own memory
  instead of the CPU's made no difference.
- The ten textures take 32 MB on the GPU, and 7.3 MB on disk.
- Cooking everything takes 11 s. With the encoder's effort at 2 instead of 1 it took 26 s, for files of
  about the same size, so 1 is the default. Cooking several assets at once gained only 4 s of those
  26, as the encoder already uses every thread; they are cooked one after another.

## Consequences

- **Faceted meshes have one level.** Their triangles share no vertices, so there is nothing to
  simplify without changing how they look.
- **Levels switch at once,** without a blend. The error of one pixel is meant to hide it.
- **The device must have** descriptor indexing with update after bind and partially bound arrays. Every
  desktop GPU with Vulkan 1.3 is expected to.
- **The tangent frame is that of each triangle,** not smoothed over its neighbours, so a strong normal
  map on a coarse, curved mesh may show the triangles. A map baked for another tool's tangents will
  not match exactly.
- **One clip at a time:** no blending between clips, and no morph targets.
- **All of a texture's sizes are loaded at once.** Streaming them will be needed when textures no longer fit.
- **Shader targets may have compiler flags of their own.** Hot reload used one target's flags for every
  shader; each shader now keeps those of its target.
