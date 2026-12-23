// glTF import (fastgltf): a .gltf or .glb file as one MeshData.
//
//   auto mesh = cook::import_gltf(path, def);          // Result<MeshData>
//
// What comes in, and how:
//   - Triangles (lists, strips and fans; points and lines are skipped). Primitives without
//     indices are drawn in order, as glTF says.
//   - Positions, in metres (`scale`), Y up (`up`: a Z-up source is turned), placed by
//     their nodes' transforms (the default scene), or one named mesh as it is. A node
//     whose transform mirrors keeps its triangles facing out.
//   - Normals, turned with their nodes. A primitive without normals is shaded flat, as
//     glTF requires.
//   - Colour: COLOR_0 (linear RGB; any alpha ignored) times the material's base colour
//     factor times `color`.
//   - Texture coordinates: TEXCOORD_0. The textures themselves are assets of their own
//     (texture/texture.hpp), named by materials, so the file's are not read.
//   - What moves it, if asked (`animated`): skins (JOINTS_0 and WEIGHTS_0), nodes that carry
//     meshes, and every animation's translations, rotations and scales. Morph targets are not
//     read.
//   - Accessors of any component type (KHR_mesh_quantization), sparse ones included.
//
// Files that require an extension the importer does not know (Draco, meshopt
// compression) are refused, naming it.
#pragma once

#include <plato/core/result.hpp>
#include <plato/geometry/imported_mesh.hpp>
#include <plato/geometry/mesh_data.hpp>
#include <plato/geometry/skeleton.hpp>

#include <filesystem>
#include <vector>

namespace plato::cook {

struct ImportStats {
    u32 nodes = 0;              ///< placed nodes with a mesh (0 when importing one mesh)
    u32 primitives = 0;         ///< triangle primitives read
    u32 skipped_primitives = 0; ///< points and lines
    u32 flat_primitives = 0;    ///< without normals, so shaded flat
};

/// The mesh `def` describes, from the glTF file at `path` (def.source already resolved).
/// Only the geometry settings are applied here (mesh, scale, up, center, color);
/// cook_mesh() does the rest. What moves an animated one goes into `rig`.
[[nodiscard]] Result<geometry::MeshData> import_gltf(const std::filesystem::path& path,
                                                     const geometry::ImportedMeshDef& def,
                                                     ImportStats* stats = nullptr,
                                                     geometry::Rig* rig = nullptr);

/// The files a glTF file reads: itself, and the external buffers it names (relative
/// URIs), in order. What has to be watched, and hashed, to know it changed.
[[nodiscard]] Result<std::vector<std::filesystem::path>>
source_files(const std::filesystem::path& path);

} // namespace plato::cook
