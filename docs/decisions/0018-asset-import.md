# 0018: Asset import and the cooker

- **Status:** accepted
- **Date:** 2026-12-18

## Context

Phase 3.6 brings in meshes made outside the engine. Until now every mesh was generated
from a `plato.Shape` definition. Hand-made models (a station, a ship hull, props) come
from Blender and other tools, and glTF 2.0 is the format they all export. A glTF file
is not what a running program should read, though:
- parsing JSON and accessors costs time on every start;
- exporters write unwelded, unordered triangles;
- the file holds much the engine ignores (cameras, animations, extensions).

The roadmap asks for an offline **cooker** that turns a source into a compact binary
(`source → .pmesh`) and for meshoptimizer to prepare the meshes for the GPU.

## Decisions

1. **An imported mesh is a definition: `plato.ImportedMesh@1` (`geometry::ImportedMeshDef`).**
   - **What it says:**
     - `source`: a `.gltf` or `.glb` path relative to the definition.
     - `mesh`: optionally, one glTF mesh by name.
     - Placement: `scale`, `up` (`"y"` or `"z"`), `center`.
     - Look: `flat` shading and a `color` multiplier.
     - Processing: `optimize`, `simplify` (a share of triangles to keep) and `simplify_error`.
   - **Checks:** `validate()` refuses an empty, absolute, rooted or non-glTF source, and
     settings out of range.
   - **In use:** a `Model` names the asset (`"sandbox.meshes.station"`) as it names a
     shape; it does not care where the mesh came from.
2. **The runtime pieces live in `geometry`; import and cooking live in a new `cook`
   module.**
   - `geometry` gains:
     - the definition;
     - the `.pmesh` codec (`mesh_file.hpp`);
     - `optimize` and `simplify` (`mesh_optimize.hpp`), with meshoptimizer linked
       privately.
   - `cook` (`plato::cook`) holds the glTF importer (fastgltf, private) and the cooker:
     - `cook_key`;
     - `cook_mesh`;
     - `load_or_cook`;
     - `cook_assets`.
   - A shipped program needs only `geometry` to read cooked meshes. fastgltf and its
     simdjson stay in tools and in development builds.
3. **The importer reads triangles, with glTF's own rules.**
   - **Scene:**
     - The default scene is walked with each node's transform.
     - With no scene, every mesh is taken as it is.
     - A named `mesh` is taken in its own frame.
   - **Primitives:**
     - Strips and fans become lists, with a strip's alternate winding fixed.
     - Points and lines are skipped and counted.
     - Missing indices mean the vertices are drawn in order.
   - **Normals and winding:**
     - Normals go through the inverse transpose of each node's matrix.
     - A primitive without normals is shaded flat, as the spec says.
     - A mirrored node (negative determinant) has its triangles turned, so they still
       face out.
   - **Colour:** `COLOR_0` × the material's `baseColorFactor` × the definition's `color`.
   - **Placement:** a Z-up source turns −90° about x; the scale applies at the root;
     `center` moves the middle of the bounds to the origin.
   - **Refused:** files that require mesh compression (Draco, `EXT_meshopt_compression`),
     each with a reason.
   - **Not read yet:** textures, UVs, skins and morph targets. They come with the
     phases that draw them.
4. **Cooking welds, optionally simplifies and flattens, then optimises.**
   - `optimize`:
     - welds identical vertices;
     - orders triangles for the vertex cache (`optimizeVertexCache`) and then for
       overdraw (`optimizeOverdraw`, threshold 1.05);
     - orders vertices for fetch.
     - It is lossless: the same triangles, the same winding.
   - `simplify` keeps borders locked and stops at the error budget even if the ratio
     asks for fewer triangles.
   - The station goes from 3,468 to 3,013 vertices (455 welded), and its average cache
     miss ratio from 3.00 to 2.61. A flat-shaded mesh welds little, since its corners
     differ by normal.
5. **The `.pmesh` file: a 64-byte header, then meshoptimizer's vertex and index codecs.**
   - **The header holds:**
     - `"PMSH"` and the format version;
     - the cook key;
     - the counts and the vertex size;
     - the encoded sizes;
     - the bounds.
   - **The codecs are lossless and decode at gigabytes a second.** Vertices come back
     bit for bit. Triangles keep their order and winding, but the index codec may start
     a triangle at another corner.
   - **Size:** the station is 36.5 KiB against 119.5 KiB raw.
   - **Decoding trusts nothing:**
     - a wrong magic number, version, size or length is refused;
     - a damaged payload fails to decode;
     - an index past the vertices is refused.
   - The format is little-endian, checked at compile time.
6. **Cooked files are named by asset and checked by content, not by time.**
   - **The name:** `<cooked dir>/<asset name>.pmesh`.
   - **The key:** a 64-bit FNV-1a hash of:
     - the cooker's version and the file format's version;
     - every setting of the definition;
     - the size and bytes of every source file (the glTF and the buffers it names).
   - **When a file is current:** its stored key matches. Copying files, switching
     branches or touching timestamps changes nothing.
   - The definition file's own bytes are not hashed: its settings are, so a comment or
     a reformat does not cook again.
7. **`plato-cook` cooks at build time; programs cook what is stale at run time.**
   - **The tool:**
     - `apps/cook` builds `plato-cook` (`--root`, `--out`, `--force`, `--check`,
       `--quiet`).
     - The `plato_cook_assets` target runs it on every build into `bin/cooked`. When
       everything is current that takes milliseconds.
     - `--check` writes nothing and exits 1 if anything is stale, for CI.
   - **The sandbox at run time:**
     - It loads each imported mesh through `load_or_cook`: a stale or missing file is
       cooked first, and the log says so.
     - With hot reload, it watches each mesh's source files, so a re-exported `.glb` is
       cooked and swapped in while it runs. An edit to the definition reloads it the
       same way.
     - `--cooked-only` reads the `.pmesh` as a shipped program would, and never cooks.
8. **fastgltf v1.0.2 and meshoptimizer v1.3, fetched with git like everything else.**
   - **Why git:** CMake's own download fails the TLS check on this machine. So simdjson
     (v5.3.0, built from its single-header source) and simdutf (v9.3.3) are fetched
     with git, and fastgltf is told not to download them.
   - **MinGW and AVX:** GCC on MinGW does not keep 32-byte stack alignment for AVX
     values it spills (GCC bug 54412), and simdjson's AVX2 kernel crashed on the
     station. On MinGW, simdjson and simdutf build without their Haswell and Icelake
     kernels and use SSE4.2, which still parses at gigabytes a second. MSVC, Clang and
     Linux keep every kernel.
   - **`plato-cook` links statically on MinGW.** It runs from the build in whatever
     shell started it, and an older `libstdc++` earlier on `PATH` (Git for Windows ships
     one) would otherwise stop it loading.

## Consequences

- Hand-made models reach the scene through the same definitions, hot reload and
  inspector as generated ones. `tools/models/make_station.py` writes the sandbox's
  station, a test model covering the importer's cases:
  - a node hierarchy, and one mesh placed four times;
  - a mirrored node;
  - u16 and u32 indices;
  - normalized u8 vertex colours;
  - a module without normals.
- A clean build cooks everything once; later builds and starts cost a hash per mesh.
  Large sources will make hashing the slow part: a cached (size, time) → key table can
  come when it matters.
- `cook` is the place for the other cookers: textures (KTX2) and later meshlets and
  LODs (`simplify` is already here).
- The importer refuses compressed glTF and ignores textures and animation. Both need
  work when the renderer can use them.
