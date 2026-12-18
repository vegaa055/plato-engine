#include <plato/core/profile.hpp>
#include <plato/voxel/mesher.hpp>

#include <array>

namespace plato::voxel {

namespace {

constexpr vec3 missing_color{1.0F, 0.0F, 1.0F};

vec3 color_of(std::span<const vec3> colors, VoxelId id) noexcept {
    return id < colors.size() ? colors[id] : missing_color;
}

/// Appends one quad on the face of axis `d` at slice coordinate `plane` (in voxels),
/// covering [u0, u0 + w) x [v0, v0 + h) on the other two axes, facing `sign` along d.
void add_quad(geometry::MeshData& mesh, int d, int sign, i32 plane, i32 u0, i32 v0, i32 w, i32 h,
              vec3 color, f32 scale) {
    const int u = (d + 1) % 3;
    const int v = (d + 2) % 3;
    const auto corner = [&](i32 du, i32 dv) {
        vec3 p(0.0F);
        p[d] = static_cast<f32>(plane) * scale;
        p[u] = static_cast<f32>(u0 + du) * scale;
        p[v] = static_cast<f32>(v0 + dv) * scale;
        return p;
    };
    vec3 normal(0.0F);
    normal[d] = static_cast<f32>(sign);
    const auto base = static_cast<u32>(mesh.vertices.size());
    // (u, v, d) is right-handed, so (0,0), (w,0), (w,h), (0,h) winds counter-clockwise
    // seen from +d; from -d the same corners are taken in the other order.
    const std::array<vec3, 4> corners{corner(0, 0), corner(w, 0), corner(w, h), corner(0, h)};
    for (const vec3& p : corners) {
        mesh.vertices.push_back({.position = p, .normal = normal, .color = color});
    }
    if (sign > 0) {
        mesh.indices.insert(mesh.indices.end(),
                            {base, base + 1, base + 2, base, base + 2, base + 3});
    } else {
        mesh.indices.insert(mesh.indices.end(),
                            {base, base + 2, base + 1, base, base + 3, base + 2});
    }
}

/// The 32 x 32 mask of faces in one slice: the voxel's id where a solid voxel at
/// `slice` along d faces an empty one at slice + sign, else 0. Indexed u + 32 v.
void face_mask(const ChunkNeighborhood& around, int d, int sign, i32 slice,
               std::array<VoxelId, chunk_size * chunk_size>& mask) {
    const int u = (d + 1) % 3;
    const int v = (d + 2) % 3;
    for (i32 j = 0; j < chunk_size; ++j) {
        for (i32 i = 0; i < chunk_size; ++i) {
            ivec3 p(0);
            p[d] = slice;
            p[u] = i;
            p[v] = j;
            const VoxelId id = around.at(p);
            ivec3 next = p;
            next[d] += sign;
            mask[static_cast<usize>(i + chunk_size * j)] =
                id != empty_voxel && around.at(next) == empty_voxel ? id : empty_voxel;
        }
    }
}

template <bool Greedy>
geometry::MeshData mesh_faces(const ChunkNeighborhood& around, std::span<const vec3> colors,
                              f64 voxel_size) {
    geometry::MeshData mesh;
    const auto scale = static_cast<f32>(voxel_size);
    std::array<VoxelId, chunk_size * chunk_size> mask{};
    for (int d = 0; d < 3; ++d) {
        for (const int sign : {1, -1}) {
            for (i32 slice = 0; slice < chunk_size; ++slice) {
                face_mask(around, d, sign, slice, mask);
                const i32 plane = sign > 0 ? slice + 1 : slice;
                for (i32 j = 0; j < chunk_size; ++j) {
                    for (i32 i = 0; i < chunk_size;) {
                        const VoxelId id = mask[static_cast<usize>(i + chunk_size * j)];
                        if (id == empty_voxel) {
                            ++i;
                            continue;
                        }
                        i32 w = 1;
                        i32 h = 1;
                        if constexpr (Greedy) {
                            while (i + w < chunk_size &&
                                   mask[static_cast<usize>(i + w + chunk_size * j)] == id) {
                                ++w;
                            }
                            // Grow down while the whole next row matches.
                            for (; j + h < chunk_size; ++h) {
                                bool row = true;
                                for (i32 k = 0; k < w && row; ++k) {
                                    row = mask[static_cast<usize>(i + k + chunk_size * (j + h))] ==
                                          id;
                                }
                                if (!row) {
                                    break;
                                }
                            }
                            for (i32 y = 0; y < h; ++y) {
                                for (i32 x = 0; x < w; ++x) {
                                    mask[static_cast<usize>(i + x + chunk_size * (j + y))] =
                                        empty_voxel;
                                }
                            }
                        }
                        add_quad(mesh, d, sign, plane, i, j, w, h, color_of(colors, id), scale);
                        i += w;
                    }
                }
            }
        }
    }
    return mesh;
}

} // namespace

ChunkNeighborhood ChunkNeighborhood::gather(const VoxelVolume& volume, ivec3 chunk) {
    PLATO_PROFILE_ZONE("Gather voxel neighbourhood");
    ChunkNeighborhood out;
    if (const auto* entry = volume.find(chunk)) {
        if (entry->chunk.uniform()) {
            const VoxelId id = entry->chunk.get_index(0);
            for (i32 z = 0; z < chunk_size; ++z) {
                for (i32 y = 0; y < chunk_size; ++y) {
                    for (i32 x = 0; x < chunk_size; ++x) {
                        out.put({x, y, z}, id);
                    }
                }
            }
        } else {
            std::vector<VoxelId> decoded(chunk_voxels);
            entry->chunk.decode(decoded);
            for (i32 z = 0; z < chunk_size; ++z) {
                for (i32 y = 0; y < chunk_size; ++y) {
                    for (i32 x = 0; x < chunk_size; ++x) {
                        out.put({x, y, z}, decoded[voxel_index({x, y, z})]);
                    }
                }
            }
        }
    }
    // The six face layers of the neighbours.
    for (int d = 0; d < 3; ++d) {
        const int u = (d + 1) % 3;
        const int v = (d + 2) % 3;
        for (const int sign : {-1, 1}) {
            ivec3 neighbour = chunk;
            neighbour[d] += sign;
            const auto* entry = volume.find(neighbour);
            if (entry == nullptr) {
                continue; // empty: the border stays empty
            }
            for (i32 j = 0; j < chunk_size; ++j) {
                for (i32 i = 0; i < chunk_size; ++i) {
                    ivec3 there(0); // in the neighbour
                    there[d] = sign > 0 ? 0 : chunk_size - 1;
                    there[u] = i;
                    there[v] = j;
                    ivec3 here = there; // in this chunk's padded frame
                    here[d] = sign > 0 ? chunk_size : -1;
                    out.put(here, entry->chunk.get(there));
                }
            }
        }
    }
    return out;
}

geometry::MeshData greedy_mesh(const ChunkNeighborhood& around, std::span<const vec3> colors,
                               f64 voxel_size) {
    PLATO_PROFILE_ZONE("Greedy mesh");
    return mesh_faces<true>(around, colors, voxel_size);
}

geometry::MeshData naive_mesh(const ChunkNeighborhood& around, std::span<const vec3> colors,
                              f64 voxel_size) {
    return mesh_faces<false>(around, colors, voxel_size);
}

} // namespace plato::voxel
