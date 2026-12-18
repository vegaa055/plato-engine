# 0016: Voxels

- **Status:** accepted
- **Date:** 2026-12-18

## Context

Phase 3.4 adds voxel bodies: asteroids that can be carved and built on. The roadmap asks
for a chunked grid (`ivec3 → 32³ chunk` in a hash map), palette compression, greedy
meshing on worker threads, FastNoise2 generation, and adding and removing voxels.
Milestone 3 wants a carvable voxel asteroid in the low-poly field. Later phases will
want much larger volumes (planet surfaces), collision against voxels and persistent
edits, so the storage and meshing should not assume a small, fixed-size body.

## Decisions

1. **A module of its own, below render (`plato::voxel`).** It depends on `core`,
   `geometry` (it produces `MeshData`) and `reflect` (the body definition), and
   privately on FastNoise2. It knows nothing of the GPU, ECS or assets; apps own
   volumes and upload their meshes, like generated shapes (ADR 0013). This replaces
   the planned `voxel ──► ecs, assets` direction: nothing needed it.
2. **Chunks of 32³, palette-compressed (`voxel::Chunk`).** A voxel is a `u16`
   `VoxelId` (0 empty). Each chunk keeps a palette of the ids it holds and bit-packed
   indices of 0, 1, 2, 4, 8 or 16 bits: powers of two, so an index never straddles a
   word. A chunk of one id stores no indices at all (an empty or solid chunk is a few
   bytes; 64 KiB raw), a chunk of two ids 4 KiB. Palette entries count their voxels;
   an entry that falls to zero is reused by the next new id, so carving and filling
   does not grow the palette, and `compact()` narrows a chunk when edits are done.
3. **A hash map of chunks (`voxel::VoxelVolume`).** `std::unordered_map<ivec3, Chunk>`
   with a spatial hash; missing chunks are empty, chunks are made by the first solid
   voxel set in them and removed by `prune()`. Coordinates round down, so negative ones
   work. An edit marks its chunk dirty, and the face neighbour when the voxel is on a
   face of its chunk; each chunk carries a revision. Edits: single voxels, spheres,
   boxes. Ray casts walk voxels with Amanatides and Woo's traversal and return the
   voxel and the face entered: what a carve or build tool needs.
4. **Greedy meshing on a copy (`voxel::greedy_mesh`).** For each of six directions and
   32 slices, the visible faces form a 32 x 32 mask of ids; equal neighbours merge into
   rows, rows into rectangles, each one quad. The mesher reads a `ChunkNeighborhood`: a
   34³ copy of the chunk with one layer of each face neighbour (faces against solid
   neighbours are hidden, so chunks join without internal walls). Gathering the copy is
   the only step that reads the volume, so it happens on the thread that owns the
   volume and the meshing runs anywhere. Positions are metres from the chunk's corner:
   each chunk is its own mesh, placed by an instance, so precision does not depend on
   how far a chunk is from the body's centre. Merged quads meet in T-junctions, which
   can show a pixel of background along them; welding would cost the merging.
5. **A meshing queue on the job system (`voxel::MeshingQueue`).** `submit()` gathers the
   neighbourhood and queues the meshing as a high-priority job; `collect()` returns
   what has finished. Results can finish out of order, so each submission gets a
   ticket and the newest ticket shown per chunk wins; an empty result keeps its ticket
   too, so an older mesh cannot reappear after a chunk is carved away.
6. **Bodies are definitions (`plato.VoxelBody@1`).** Voxel size, radius, seed, fBm
   frequency, octaves and roughness, crust depth, the list of voxel types (name and
   colour; id = place + 1) and which type is the surface, the interior and the veins.
   `validate()` bounds every value and refuses more than 4096 voxels across.
7. **FastNoise2 for generation.** One SIMD call fills a chunk's 32³ samples per field
   (the surface fBm and the vein field); the widest SIMD the CPU has is picked at run
   time. Its results can differ in the last bits between SIMD levels (fused
   multiply-adds; measured up to 2e-4 between SSE2 and AVX2) and between optimisation
   levels, so a voxel right on the surface may differ between machines or builds. Voxel
   data that must match everywhere is saved, not generated again. Plato's own noise
   (`core/noise.hpp`) stays for shapes, where determinism matters more than speed.

## Consequences

- The sandbox's asteroid (`assets/sandbox/voxels/asteroid.voxels.json`, 8 m, 25 cm
  voxels) is 32 chunks and about 140 000 voxels, generated on the job threads once its
  definition has loaded (about 6 ms in Release, 120 ms in Debug). A new version of the
  file, or another body named in the inspector, generates it again; a file that failed
  to load is generated once it is fixed. Left click carves a sphere where the mouse points,
  middle click or G builds one on the face, with the type that was hit; the voxel under
  the mouse is outlined with debug draw, and the stats panel has the counts, the
  memory and the brush size. `--voxel-stress` carves and builds every few frames.
- Edits are not saved yet: a world file keeps `sandbox.Voxels` (which body, which
  material) and loading it generates the voxels again. A binary chunk format, saved
  beside the world or cooked, belongs with the asset cooker (3.6).
- Meshing is per chunk and whole: an edit re-meshes every chunk it touched (up to 8 for
  a small brush, more across corners). At 32³ that is about 1.5 ms a chunk on a worker
  in Release (7 ms in Debug), so an edit's meshes are up a frame or two later. The
  masks are built voxel by voxel; binary (bitmask) greedy meshing is the next step if
  that ever shows.
- No level of detail and no collision yet: both read the same chunks later (LOD in the
  planet work, collision with Jolt in the physics phases).
- FastNoise2 is fetched with FastSIMD (through CPM) at configure time; the vcpkg presets
  take the `fastnoise2` port.
