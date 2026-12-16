# 0013: Procedural primitives and asteroids

- **Status:** accepted
- **Date:** 2026-12-16

## Context

Phase 3.1 starts the simple-worlds phase: space scenes built from procedural geometry
(boxes, spheres, cylinders, low-poly asteroids) with the faceted look, before materials
(3.2), voxels (3.4) and imported models (3.6). Until now the renderer owned `MeshData`
and its only generator, `make_box`, and the sandbox made its three meshes in code. The
engine's data rule (ARCHITECTURE §4) says what a thing looks like should be a definition
asset, not code, and voxels and physics (collision shapes) will need meshes without a
GPU.

## Decisions

1. **A `geometry` module owns CPU meshes.** `geometry::Vertex` and `MeshData` moved out of
   render (which keeps `render::Vertex` and `render::MeshData` as aliases) into a module
   that depends only on core and reflect. Generators, mesh utilities (`flatten`,
   `compute_smooth_normals`, `bounds`, `signed_volume`, `is_closed`) and shapes live
   there. Voxel meshing and physics shapes can use it without linking the renderer.

2. **Primitives are sized by full extents and stay closed.** `make_box`, `make_uv_sphere`,
   `make_icosphere` and `make_cylinder` take a `vec3 size` (a size of 1 is a metre
   across; unequal axes give cuboids, ellipsoids and elliptic cylinders). `make_box`
   used to take half extents: its callers changed with it. Every mesh is closed and
   winds counter-clockwise from outside (ADR 0005); tests weld vertices by position and
   check that every edge is shared once in each direction, that the signed volume is
   positive and close to the true volume, and that every face points outward.
   Ellipsoid normals are the true surface normals (the gradient), not the stretched
   sphere's.

3. **Flat shading is a property of the mesh, not the shader.** `Shading::Flat` gives each
   triangle its own three vertices with the face normal and one colour (`flatten`);
   `Shading::Smooth` shares vertices and averages normals. The shader stays one shader.
   The cost is up to 6x the vertices of a smooth icosphere, which at low-poly triangle
   counts is nothing; the GPU alternative (normals from screen-space derivatives) would
   have needed a second pipeline and loses per-face colour. Cylinders keep sharp caps
   in smooth mode (separate cap vertices).

4. **Asteroids are a displaced icosphere, deterministic by seed.** `make_asteroid` starts
   from a unit icosphere (even triangles, no poles) and moves each vertex along its
   direction by fBm gradient noise (roughness, frequency, octaves), adds craters (a bowl
   with a raised rim, sizes and depths random per seed, deeper ones bigger), clamps the
   radius to at least 20%, then stretches to `size`. Colour varies with a second noise
   and darkens in crater floors. The normals are computed from the displaced triangles,
   then flattened for the faceted look. `AsteroidParams::validate` bounds every value.

5. **Seeded randomness and noise are ours, in core.** `Pcg32` (O'Neill's PCG32, checked
   against its reference output) and `noise::gradient` / `noise::fbm` use only integer
   hashing and plain double arithmetic, so a seed gives the same asteroid on every
   platform and compiler: a world can name a rock by its parameters alone. `std::`
   distributions were avoided because their algorithms are unspecified. FastNoise2 is
   still the plan for voxel terrain (3.4), where SIMD speed matters more than
   bit-identical output across machines.

6. **Shapes are definitions.** `geometry::ShapeDef` (`plato.Shape@1`) names a kind (box,
   uv_sphere, icosphere, cylinder, asteroid), a size, a detail level, flat or smooth,
   colours and the asteroid's parameters, and `geometry::generate` builds its mesh.
   Invalid shapes fail to load with a reason, like any definition. The sandbox generates
   a mesh for every `plato.Shape` in its index at start-up and generates one again when
   its shape's version changes (a file edit, or Apply in the inspector), destroying the
   old mesh only once the new one is up. Generated meshes are not cached on disk: at
   these sizes generation takes milliseconds. The cooker (3.6) is where cached binary
   meshes belong.

7. **`sandbox.Model` version 2 names shape assets.** `"mesh": "sandbox.meshes.box"`
   rather than `"box"`; a migration maps version 1 names, so older saves still load.
   The scene's rock field keeps its layout (the same random sequence) and cycles
   through eight asteroid variants; the moons are icospheres, the engine pods smooth
   cylinders, and the distant box is now a 2 km smooth UV-sphere moon.

## Consequences

- A new shape is a JSON file; no code changes and no rebuild.
- Every instance of a shape shares one mesh, so 214 rocks are 8 meshes (plus tint and
  scale per instance). Variety beyond that means more shape files, or instancing with
  per-instance parameters later.
- Shapes regenerate on the main thread. A large detail level (an icosphere at 7
  subdivisions is 327 680 triangles) stalls a frame when edited; moving generation to
  a job is straightforward when it matters.
- `make_box` takes full extents now: code written against the Phase 1.4 signature
  draws boxes twice the size.
