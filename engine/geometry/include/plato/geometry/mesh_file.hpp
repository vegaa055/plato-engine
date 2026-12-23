// Cooked meshes: the .pmesh file, what the cooker writes and programs load.
//
// Everything it takes to draw a mesh: its vertices and triangles in every level of detail,
// split into meshlets (meshlets.hpp), and what moves it, if anything does (skeleton.hpp).
//
// The MeshData is compressed without loss by meshoptimizer's vertex and index codecs (about
// a third of the raw size for typical meshes, decoded at gigabytes a second), behind a
// fixed header. Vertices come back bit for bit and triangles in the same order and
// winding, though the index codec may start a triangle at another of its corners.
//
//   offset  size  field (little-endian)
//        0     4  "PMSH"
//        4     2  format version (mesh_file_version)
//        6     2  flags (0)
//        8     8  key: a hash of what the mesh was cooked from (cook::cook_key), so a
//                 cooked file can be checked against its sources without decoding it
//       16     4  vertex count
//       20     4  index count (a multiple of 3: triangle lists)
//       24     4  vertex size in bytes (sizeof(Vertex), 44)
//       28     4  encoded vertex bytes
//       32     4  encoded index bytes
//       36    28  bounds: min xyz, max xyz, radius (f32)
//       64     4  encoded skin bytes (SkinVertex, one for each vertex); 0: it has none
//       68     4  levels
//       72     4  meshlets
//       76     4  rig bytes; 0: it has none
//       80     -  encoded vertices, encoded indices, encoded skin, the levels and meshlets
//                 as they are in memory, the rig
//
// Plain data, no engine state: anything that draws, collides or inspects a cooked mesh
// can read one.
#pragma once

#include <plato/core/result.hpp>
#include <plato/geometry/mesh_data.hpp>
#include <plato/geometry/meshlets.hpp>
#include <plato/geometry/skeleton.hpp>

#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

namespace plato::geometry {

inline constexpr u16 mesh_file_version = 2;
inline constexpr usize mesh_file_header_size = 80;

/// The header: what a file holds, without decoding it.
struct MeshFileInfo {
    u16 version = mesh_file_version;
    u64 key = 0;
    u32 vertex_count = 0;
    u32 index_count = 0;
    u32 vertex_bytes = 0; ///< encoded
    u32 index_bytes = 0;  ///< encoded
    u32 skin_bytes = 0;   ///< encoded
    u32 level_count = 0;
    u32 meshlet_count = 0;
    u32 rig_bytes = 0;
    Bounds bounds;
};

struct MeshFile {
    MeshFileInfo info;
    MeshData mesh;     ///< with the triangles of every level, one after another
    MeshDetail detail; ///< no levels if it was written without
    Rig rig;

    /// The mesh in full detail alone, for what does not draw it.
    [[nodiscard]] MeshData full_mesh() const;
};

/// The file's bytes for `mesh` (indices a multiple of 3, all within the vertices), with what
/// build_detail() made of it and its rig.
[[nodiscard]] Result<std::vector<std::byte>>
encode_mesh_file(const MeshData& mesh, u64 key, const MeshDetail& detail = {}, const Rig& rig = {});

/// The header alone: checks the magic, version and sizes against `bytes`.
[[nodiscard]] Result<MeshFileInfo> read_mesh_file_info(std::span<const std::byte> bytes);

/// The whole mesh. Fails, saying why, for a damaged or truncated file, or indices that
/// point past the vertices.
[[nodiscard]] Result<MeshFile> decode_mesh_file(std::span<const std::byte> bytes);

/// encode_mesh_file() written atomically to `path` (its folder made if need be).
[[nodiscard]] Result<> write_mesh_file(const std::filesystem::path& path, const MeshData& mesh,
                                       u64 key, const MeshDetail& detail = {}, const Rig& rig = {});
/// decode_mesh_file() of the file at `path`.
[[nodiscard]] Result<MeshFile> read_mesh_file(const std::filesystem::path& path);

} // namespace plato::geometry
