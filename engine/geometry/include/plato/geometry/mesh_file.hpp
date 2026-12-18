// Cooked meshes: the .pmesh file, what the cooker writes and programs load.
//
// A MeshData, compressed without loss by meshoptimizer's vertex and index codecs (about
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
//       24     4  vertex size in bytes (sizeof(Vertex), 36)
//       28     4  encoded vertex bytes
//       32     4  encoded index bytes
//       36    28  bounds: min xyz, max xyz, radius (f32)
//       64     -  encoded vertices, then encoded indices
//
// Plain data, no engine state: anything that draws, collides or inspects a cooked mesh
// can read one.
#pragma once

#include <plato/core/result.hpp>
#include <plato/geometry/mesh_data.hpp>

#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

namespace plato::geometry {

inline constexpr u16 mesh_file_version = 1;
inline constexpr usize mesh_file_header_size = 64;

/// The header: what a file holds, without decoding it.
struct MeshFileInfo {
    u16 version = mesh_file_version;
    u64 key = 0;
    u32 vertex_count = 0;
    u32 index_count = 0;
    u32 vertex_bytes = 0; ///< encoded
    u32 index_bytes = 0;  ///< encoded
    Bounds bounds;
};

struct MeshFile {
    MeshFileInfo info;
    MeshData mesh;
};

/// The file's bytes for `mesh` (indices a multiple of 3, all within the vertices).
[[nodiscard]] Result<std::vector<std::byte>> encode_mesh_file(const MeshData& mesh, u64 key);

/// The header alone: checks the magic, version and sizes against `bytes`.
[[nodiscard]] Result<MeshFileInfo> read_mesh_file_info(std::span<const std::byte> bytes);

/// The whole mesh. Fails, saying why, for a damaged or truncated file, or indices that
/// point past the vertices.
[[nodiscard]] Result<MeshFile> decode_mesh_file(std::span<const std::byte> bytes);

/// encode_mesh_file() written atomically to `path` (its folder made if need be).
[[nodiscard]] Result<> write_mesh_file(const std::filesystem::path& path, const MeshData& mesh,
                                       u64 key);
/// decode_mesh_file() of the file at `path`.
[[nodiscard]] Result<MeshFile> read_mesh_file(const std::filesystem::path& path);

} // namespace plato::geometry
