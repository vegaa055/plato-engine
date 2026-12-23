# 0035: Planet terrain

- **Status:** accepted
- **Date:** 2026-12-22

## Context

Phase 6.3 asks for planets with ground: a cube-sphere quadtree, heights from noise or a
heightmap, and no cracks between levels of detail. It has to hold from orbit to standing on
the surface of something the size of the Earth. There a 32-bit float in metres is good to
half a metre, and the finest detail wanted is half a metre too.

## Decisions

1. **Six quadtrees of patches, each 32 × 32 squares.** A level halves a patch's side. The
   Earth takes 21 levels to reach squares under half a metre.
   - **Face to sphere** by the map x√(1 − (y² + z²)/2 + y²z²/3), which keeps squares within
     1.6 times each other's area. It treats the axes alike, so a point on an edge of the cube
     comes out the same from both faces, bit for bit.
2. **Heights are a definition,** `plato.Terrain`: a heightmap (16-bit, longitude by latitude)
   plus layers of rolling noise, ridges or craters, and colours by height. It is hot-reloaded
   like any other. Worker threads make the vertices, from the same double-precision function
   the camera asks how high the ground is.
3. **Vertices are whole numbers** of the planet's grid unit, a power of two (8 mm for the
   Earth), measured from its centre.
   - **Nothing jitters:** the camera's place is split into whole units and a remainder, so
     the GPU subtracts integers, exactly.
   - **Nothing leaks:** two patches with a vertex in common hold the same integers, and the
     same sums on them give the same bits. The shader is compiled with `-fp-mode precise` so
     that they are the same sums.
4. **No cracks, by construction rather than by skirts.** Skirts hide cracks behind extra
   walls, which show at grazing angles and stop the mesh being closed.
   - **Neighbours are at most one level apart.** A patch splits only if every patch across
     its edges is at its level already.
   - **On an edge with a coarser patch,** the finer one moves the vertices the coarser one
     lacks onto ones it has.
   - **A patch splits only when all four children are there.** Until then it is drawn itself,
     so the mesh is closed while patches are still being made, in whatever order they come.
5. **Changing level does not show.** With distance, a patch blends into its parent's shape,
   normals and colours, and has reached it by the time the parent takes over. Squares are all
   cut along the same diagonal, so four children can match their parent exactly.
6. **A patch splits when the eye is nearer than `detail` times its size** (4 unless the
   entity says otherwise). The view's sides decide what is drawn but not what is split, so
   turning the head finds everything ready. What lies beyond the horizon is neither.
7. **One instanced draw a planet.** Every patch has the same number of vertices, so they sit
   in slots of large buffers and one index buffer serves all. The vertex shader finds a
   patch's vertices through a pointer.
8. **The modules:** `plato::terrain` makes and chooses patches with no GPU, so all of the
   above is tested everywhere. `plato::render` draws them. What they share, the vertex, is in
   `plato::geometry`.
9. **In the sandbox,** `sandbox.Terrain` puts a definition's ground on an entity. Near it, up
   is away from the planet, the camera stays above the surface, and flying is no faster than
   would cross its height above the ground in a second.

## Tested

- **The drawn mesh is closed.** A test repeats the vertex shader's sums on the CPU, in
  floats, for every patch chosen. Every side of every triangle must have exactly one other
  against it, compared by bits, and the whole must have a sphere's Euler number. It holds
  over a face, an edge and a corner of the cube, and at every step while patches arrive in
  random order. With the one-level rule taken out, it fails.
- **On the GPU,** against a magenta sky, no pixel below the horizon showed sky in ten views
  of the two shipped bodies. With the edge rule taken out of the shader, three views of
  five did.

## Measured

On an RTX 2080 Ti and 12 threads, Release, `planet_terrain` at 1280 × 720:

| Camera above the ground | Patches drawn | Triangles | GPU | Choosing |
|---|---|---|---|---|
| 9,000 km | 49 | 0.1 M | 0.04 ms | 0.05 ms |
| 300 km | 235 | 0.5 M | 0.2 ms | 0.4 ms |
| 9 km | 414 | 0.8 M | 0.3 ms | 0.6 ms |
| 2 m | 970 | 2.0 M | 1.8 ms | 1.3 ms |

A patch takes 2.5 ms to make on an otherwise idle machine, and about 8 ms with every thread
making them. Everything needed at 2 m is some 4,700 patches (127 MB), about 3 to 4 s of work
after a jump from nowhere; the coarse ones come first.

## Consequences

- **By itself it is only drawn.** Rigid bodies land on it where the planet has a
  `plato.GroundCollider` (ADR 0039).
- **It receives shadows and casts none.** Slopes are shaded and the planet has a night side,
  but a mountain throws no shadow on the valley.
- **There is no air** (atmospheric scattering is Phase 7.4), so horizons are hard and black.
- **After a jump to low altitude,** the camera can be under the coarse ground that stands in
  for the first few tenths of a second, and see through it.
- **Features stay above the surface.** Heights are one number a direction: no caves or
  overhangs. Voxel bodies have those.
