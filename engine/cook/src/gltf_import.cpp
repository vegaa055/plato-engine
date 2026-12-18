#include <plato/cook/gltf_import.hpp>
#include <plato/core/profile.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <variant>

#include <fastgltf/core.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fastgltf/tools.hpp>

namespace plato::cook {
namespace {

using geometry::MeshData;
using geometry::Vertex;

/// What the parser accepts. Most of these only describe materials and textures, which
/// the importer ignores, so files using them still import; the compression ones parse
/// but are refused below, since their buffers would need decoding first.
constexpr fastgltf::Extensions parsed_extensions =
    fastgltf::Extensions::KHR_texture_transform | fastgltf::Extensions::KHR_texture_basisu |
    fastgltf::Extensions::MSFT_texture_dds | fastgltf::Extensions::KHR_mesh_quantization |
    fastgltf::Extensions::EXT_meshopt_compression | fastgltf::Extensions::KHR_lights_punctual |
    fastgltf::Extensions::EXT_texture_webp | fastgltf::Extensions::KHR_materials_specular |
    fastgltf::Extensions::KHR_materials_ior | fastgltf::Extensions::KHR_materials_iridescence |
    fastgltf::Extensions::KHR_materials_volume | fastgltf::Extensions::KHR_materials_transmission |
    fastgltf::Extensions::KHR_materials_clearcoat |
    fastgltf::Extensions::KHR_materials_emissive_strength |
    fastgltf::Extensions::KHR_materials_sheen | fastgltf::Extensions::KHR_materials_unlit |
    fastgltf::Extensions::KHR_materials_anisotropy | fastgltf::Extensions::EXT_mesh_gpu_instancing |
    fastgltf::Extensions::KHR_materials_pbrSpecularGlossiness |
    fastgltf::Extensions::KHR_materials_dispersion | fastgltf::Extensions::KHR_materials_variants |
    fastgltf::Extensions::KHR_accessor_float64 | fastgltf::Extensions::KHR_draco_mesh_compression;

constexpr std::array<std::string_view, 3> unreadable_extensions = {
    "EXT_meshopt_compression", "KHR_meshopt_compression", "KHR_draco_mesh_compression"};

Result<fastgltf::Asset> load_asset(const std::filesystem::path& path, fastgltf::Options options,
                                   fastgltf::Category categories) {
    auto data = fastgltf::GltfDataBuffer::FromPath(path);
    if (data.error() != fastgltf::Error::None) {
        return fail(ErrorCode::IoError, "{}: cannot read ({})", path.string(),
                    fastgltf::getErrorMessage(data.error()));
    }
    fastgltf::Parser parser(parsed_extensions);
    auto asset = parser.loadGltf(data.get(), path.parent_path(), options, categories);
    if (asset.error() != fastgltf::Error::None) {
        return fail(ErrorCode::InvalidData, "{}: {} ({})", path.string(),
                    fastgltf::getErrorMessage(asset.error()),
                    fastgltf::getErrorName(asset.error()));
    }
    for (const std::string& required : asset->extensionsRequired) {
        if (std::ranges::find(unreadable_extensions, required) != unreadable_extensions.end()) {
            return fail(ErrorCode::Unsupported,
                        "{}: compressed with {}, which the importer cannot decode yet; export "
                        "it uncompressed",
                        path.string(), required);
        }
    }
    return std::move(asset.get());
}

dmat4 to_glm(const fastgltf::math::fmat4x4& m) {
    dmat4 out(1.0);
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            out[c][r] = static_cast<f64>(m[static_cast<usize>(c)][static_cast<usize>(r)]);
        }
    }
    return out;
}

/// Reads one accessor of 3 or 4 components as vec3s (a fourth is dropped).
std::vector<vec3> read_vec3(const fastgltf::Asset& asset, const fastgltf::Accessor& accessor) {
    std::vector<vec3> out;
    out.reserve(accessor.count);
    if (accessor.type == fastgltf::AccessorType::Vec4) {
        fastgltf::iterateAccessor<glm::vec4>(asset, accessor,
                                             [&](glm::vec4 v) { out.emplace_back(v); });
    } else if (accessor.type == fastgltf::AccessorType::Vec3) {
        fastgltf::iterateAccessor<glm::vec3>(asset, accessor,
                                             [&](glm::vec3 v) { out.push_back(v); });
    }
    return out;
}

/// The triangle-list indices of a primitive: its own (lists, strips, fans) or, without
/// any, the vertices in order.
std::vector<u32> triangle_indices(const fastgltf::Asset& asset,
                                  const fastgltf::Primitive& primitive, usize vertex_count) {
    std::vector<u32> order;
    if (primitive.indicesAccessor) {
        const fastgltf::Accessor& accessor = asset.accessors[*primitive.indicesAccessor];
        order.reserve(accessor.count);
        fastgltf::iterateAccessor<u32>(asset, accessor, [&](u32 i) { order.push_back(i); });
    } else {
        order.resize(vertex_count);
        for (usize i = 0; i < vertex_count; ++i) {
            order[i] = static_cast<u32>(i);
        }
    }
    std::vector<u32> out;
    switch (primitive.type) {
    case fastgltf::PrimitiveType::Triangles:
        out = std::move(order);
        out.resize(out.size() / 3 * 3);
        break;
    case fastgltf::PrimitiveType::TriangleStrip:
        for (usize i = 2; i < order.size(); ++i) {
            // Every other triangle is wound the other way; swap to keep them all CCW.
            if (i % 2 == 0) {
                out.insert(out.end(), {order[i - 2], order[i - 1], order[i]});
            } else {
                out.insert(out.end(), {order[i - 1], order[i - 2], order[i]});
            }
        }
        break;
    case fastgltf::PrimitiveType::TriangleFan:
        for (usize i = 2; i < order.size(); ++i) {
            out.insert(out.end(), {order[0], order[i - 1], order[i]});
        }
        break;
    default: break;
    }
    return out;
}

struct Placement {
    dmat4 transform{1.0}; ///< source units, source axes -> metres, Y up
    vec3 color{1.0F};
};

/// Appends one primitive, placed by `placement`.
Result<> append_primitive(MeshData& out, const fastgltf::Asset& asset,
                          const fastgltf::Primitive& primitive, const Placement& placement,
                          ImportStats& stats) {
    if (primitive.type != fastgltf::PrimitiveType::Triangles &&
        primitive.type != fastgltf::PrimitiveType::TriangleStrip &&
        primitive.type != fastgltf::PrimitiveType::TriangleFan) {
        ++stats.skipped_primitives;
        return {};
    }
    const auto position_attribute = primitive.findAttribute("POSITION");
    if (position_attribute == primitive.attributes.end()) {
        return fail(ErrorCode::InvalidData, "a primitive has no POSITION");
    }
    const fastgltf::Accessor& position_accessor =
        asset.accessors[position_attribute->accessorIndex];
    if (position_accessor.type != fastgltf::AccessorType::Vec3) {
        return fail(ErrorCode::InvalidData, "POSITION is not a vec3");
    }
    const std::vector<vec3> positions = read_vec3(asset, position_accessor);

    std::vector<vec3> normals;
    if (const auto it = primitive.findAttribute("NORMAL"); it != primitive.attributes.end()) {
        normals = read_vec3(asset, asset.accessors[it->accessorIndex]);
    }
    std::vector<vec3> colors;
    if (const auto it = primitive.findAttribute("COLOR_0"); it != primitive.attributes.end()) {
        colors = read_vec3(asset, asset.accessors[it->accessorIndex]);
    }
    vec3 base{1.0F};
    if (primitive.materialIndex && *primitive.materialIndex < asset.materials.size()) {
        const auto& factor = asset.materials[*primitive.materialIndex].pbrData.baseColorFactor;
        base = vec3(factor[0], factor[1], factor[2]);
    }
    std::vector<u32> indices = triangle_indices(asset, primitive, positions.size());
    if (!std::ranges::all_of(indices, [&](u32 i) { return i < positions.size(); })) {
        return fail(ErrorCode::InvalidData, "an index points past the {} vertices",
                    positions.size());
    }

    const dmat4& m = placement.transform;
    const dmat3 normal_matrix = glm::transpose(glm::inverse(dmat3(m)));
    // A mirroring transform turns counter-clockwise triangles clockwise: swap them back.
    const bool mirrored = glm::determinant(dmat3(m)) < 0.0;
    const vec3 tint = placement.color * base;

    const auto vertex_at = [&](u32 i, vec3 normal) {
        const dvec3 p = dvec3(m * dvec4(dvec3(positions[i]), 1.0));
        const vec3 color = (i < colors.size() ? colors[i] : vec3(1.0F)) * tint;
        return Vertex{.position = vec3(p), .normal = normal, .color = color};
    };
    const auto base_index = static_cast<u32>(out.vertices.size());
    const bool has_normals = normals.size() == positions.size();
    if (has_normals) {
        for (usize i = 0; i < positions.size(); ++i) {
            dvec3 n = normal_matrix * dvec3(normals[i]);
            const f64 length = glm::length(n);
            n = length > 1e-12 ? n / length : dvec3(0.0, 1.0, 0.0);
            out.vertices.push_back(vertex_at(static_cast<u32>(i), vec3(n)));
        }
        for (usize t = 0; t + 2 < indices.size(); t += 3) {
            const u32 a = indices[t];
            const u32 b = mirrored ? indices[t + 2] : indices[t + 1];
            const u32 c = mirrored ? indices[t + 1] : indices[t + 2];
            out.indices.insert(out.indices.end(), {base_index + a, base_index + b, base_index + c});
        }
    } else {
        // No normals: flat, a vertex triple per triangle with the face's normal.
        ++stats.flat_primitives;
        for (usize t = 0; t + 2 < indices.size(); t += 3) {
            u32 corner[3] = {indices[t], indices[t + 1], indices[t + 2]};
            if (mirrored) {
                std::swap(corner[1], corner[2]);
            }
            const dvec3 a = dvec3(m * dvec4(dvec3(positions[corner[0]]), 1.0));
            const dvec3 b = dvec3(m * dvec4(dvec3(positions[corner[1]]), 1.0));
            const dvec3 c = dvec3(m * dvec4(dvec3(positions[corner[2]]), 1.0));
            const dvec3 cross = glm::cross(b - a, c - a);
            const f64 length = glm::length(cross);
            if (!(length > 1e-20)) {
                continue; // degenerate
            }
            const vec3 n = vec3(cross / length);
            const auto first = static_cast<u32>(out.vertices.size());
            for (const u32 i : corner) {
                out.vertices.push_back(vertex_at(i, n));
            }
            out.indices.insert(out.indices.end(), {first, first + 1, first + 2});
        }
    }
    ++stats.primitives;
    return {};
}

Result<> append_mesh(MeshData& out, const fastgltf::Asset& asset, const fastgltf::Mesh& mesh,
                     const Placement& placement, ImportStats& stats) {
    for (const fastgltf::Primitive& primitive : mesh.primitives) {
        if (auto appended = append_primitive(out, asset, primitive, placement, stats); !appended) {
            return fail(appended.error().code, "mesh '{}': {}", mesh.name,
                        appended.error().message);
        }
    }
    return {};
}

std::string mesh_names(const fastgltf::Asset& asset) {
    std::string names;
    for (const fastgltf::Mesh& mesh : asset.meshes) {
        names += names.empty() ? "" : ", ";
        names += mesh.name.empty() ? "(unnamed)" : mesh.name;
    }
    return names.empty() ? "none" : names;
}

} // namespace

Result<MeshData> import_gltf(const std::filesystem::path& path,
                             const geometry::ImportedMeshDef& def, ImportStats* stats_out) {
    PLATO_PROFILE_ZONE("cook::import_gltf");
    if (auto valid = def.validate(); !valid) {
        return std::unexpected(std::move(valid.error()));
    }
    auto asset = load_asset(path, fastgltf::Options::LoadExternalBuffers,
                            fastgltf::Category::OnlyRenderable);
    if (!asset) {
        return std::unexpected(std::move(asset.error()));
    }

    // Source to Plato: turn a Z-up source (z becomes y, y becomes -z), then scale.
    dmat4 root = glm::scale(dmat4(1.0), dvec3(static_cast<f64>(def.scale)));
    if (def.up == "z") {
        root = root * glm::rotate(dmat4(1.0), -glm::half_pi<f64>(), dvec3(1.0, 0.0, 0.0));
    }
    const Placement placed{.transform = root, .color = def.color};

    MeshData mesh;
    ImportStats stats;
    if (!def.mesh.empty()) {
        const auto found = std::ranges::find(asset->meshes, def.mesh, &fastgltf::Mesh::name);
        if (found == asset->meshes.end()) {
            return fail(ErrorCode::NotFound, "{}: no mesh '{}' (it has: {})", path.string(),
                        def.mesh, mesh_names(*asset));
        }
        if (auto appended = append_mesh(mesh, *asset, *found, placed, stats); !appended) {
            return fail(appended.error().code, "{}: {}", path.string(), appended.error().message);
        }
    } else if (asset->scenes.empty()) {
        // No scene: every mesh as it is.
        for (const fastgltf::Mesh& each : asset->meshes) {
            if (auto appended = append_mesh(mesh, *asset, each, placed, stats); !appended) {
                return fail(appended.error().code, "{}: {}", path.string(),
                            appended.error().message);
            }
        }
    } else {
        const usize scene = asset->defaultScene.value_or(0);
        Result<> failed;
        fastgltf::iterateSceneNodes(
            *asset, scene, fastgltf::math::fmat4x4(),
            [&](fastgltf::Node& node, const fastgltf::math::fmat4x4& world) {
                if (!failed || !node.meshIndex) {
                    return;
                }
                ++stats.nodes;
                const Placement at{.transform = root * to_glm(world), .color = def.color};
                failed = append_mesh(mesh, *asset, asset->meshes[*node.meshIndex], at, stats);
            });
        if (!failed) {
            return fail(failed.error().code, "{}: {}", path.string(), failed.error().message);
        }
    }
    if (mesh.indices.empty()) {
        return fail(ErrorCode::InvalidData, "{}: no triangles to import", path.string());
    }
    if (def.center) {
        const geometry::Bounds box = geometry::bounds(mesh);
        const vec3 middle = (box.min + box.max) * 0.5F;
        for (Vertex& vertex : mesh.vertices) {
            vertex.position -= middle;
        }
    }
    if (stats_out != nullptr) {
        *stats_out = stats;
    }
    return mesh;
}

Result<std::vector<std::filesystem::path>> source_files(const std::filesystem::path& path) {
    auto asset = load_asset(path, fastgltf::Options::None, fastgltf::Category::Buffers);
    if (!asset) {
        return std::unexpected(std::move(asset.error()));
    }
    std::vector<std::filesystem::path> files = {path};
    for (const fastgltf::Buffer& buffer : asset->buffers) {
        if (const auto* uri = std::get_if<fastgltf::sources::URI>(&buffer.data);
            uri != nullptr && uri->uri->isLocalPath()) {
            files.push_back(path.parent_path() / uri->uri->fspath());
        }
    }
    return files;
}

} // namespace plato::cook
