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
    /// For meshes that move: the joint of the node it hangs on, or, for a skin's mesh, the
    /// joint of each of the skin's.
    bool moves = false;
    u32 joint = 0;
    std::vector<u32> skin_joints = {};
};

std::vector<vec2> read_vec2(const fastgltf::Asset& asset, const fastgltf::Accessor& accessor) {
    std::vector<vec2> out;
    if (accessor.type == fastgltf::AccessorType::Vec2) {
        out.reserve(accessor.count);
        fastgltf::iterateAccessor<glm::vec2>(asset, accessor,
                                             [&](glm::vec2 v) { out.push_back(v); });
    }
    return out;
}

/// `weights` as bytes that add up to 255: rounded down, then what is left to those that lost
/// the most.
std::array<u8, 4> byte_weights(vec4 weights) {
    weights = glm::max(weights, vec4(0.0F));
    const f32 sum = weights.x + weights.y + weights.z + weights.w;
    if (!(sum > 0.0F)) {
        return {255, 0, 0, 0};
    }
    std::array<u8, 4> bytes{};
    std::array<f32, 4> lost{};
    u32 left = 255;
    for (usize i = 0; i < 4; ++i) {
        const f32 exact = weights[static_cast<int>(i)] / sum * 255.0F;
        const auto whole = std::min(static_cast<u32>(exact), left);
        bytes[i] = static_cast<u8>(whole);
        lost[i] = exact - static_cast<f32>(whole);
        left -= whole;
    }
    for (; left > 0; --left) {
        const auto most = std::ranges::max_element(lost);
        const auto i = static_cast<usize>(std::distance(lost.begin(), most));
        ++bytes[i];
        *most -= 1.0F;
    }
    return bytes;
}

/// Which joints each vertex of a primitive follows.
Result<std::vector<geometry::SkinVertex>> read_skin(const fastgltf::Asset& asset,
                                                    const fastgltf::Primitive& primitive,
                                                    const Placement& placement, usize count) {
    std::vector<geometry::SkinVertex> skin(count);
    if (placement.skin_joints.empty()) {
        for (geometry::SkinVertex& v : skin) {
            v.joints[0] = static_cast<u8>(placement.joint);
        }
        return skin;
    }
    const auto joints = primitive.findAttribute("JOINTS_0");
    const auto weights = primitive.findAttribute("WEIGHTS_0");
    if (joints == primitive.attributes.end() || weights == primitive.attributes.end() ||
        asset.accessors[joints->accessorIndex].count != count ||
        asset.accessors[weights->accessorIndex].count != count) {
        return fail(ErrorCode::InvalidData, "a skin's primitive has no JOINTS_0 and WEIGHTS_0");
    }
    std::vector<glm::u32vec4> of(count);
    fastgltf::iterateAccessorWithIndex<glm::u32vec4>(asset, asset.accessors[joints->accessorIndex],
                                                     [&](glm::u32vec4 v, usize i) { of[i] = v; });
    fastgltf::iterateAccessorWithIndex<glm::vec4>(
        asset, asset.accessors[weights->accessorIndex], [&](glm::vec4 v, usize i) {
            const std::array<u8, 4> bytes = byte_weights(v);
            std::ranges::copy(bytes, skin[i].weights);
        });
    for (usize i = 0; i < count; ++i) {
        for (usize k = 0; k < 4; ++k) {
            // Files may name any joint where the weight is nothing.
            const u32 joint = skin[i].weights[k] == 0 ? 0 : of[i][static_cast<int>(k)];
            if (joint >= placement.skin_joints.size()) {
                return fail(ErrorCode::InvalidData, "a vertex follows joint {} of a skin of {}",
                            joint, placement.skin_joints.size());
            }
            skin[i].joints[k] = static_cast<u8>(placement.skin_joints[joint]);
        }
    }
    return skin;
}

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
    std::vector<vec2> uvs;
    if (const auto it = primitive.findAttribute("TEXCOORD_0"); it != primitive.attributes.end()) {
        uvs = read_vec2(asset, asset.accessors[it->accessorIndex]);
    }
    std::vector<geometry::SkinVertex> skin;
    if (placement.moves) {
        auto read = read_skin(asset, primitive, placement, positions.size());
        if (!read) {
            return std::unexpected(std::move(read.error()));
        }
        skin = std::move(*read);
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

    const auto add_vertex = [&](u32 i, vec3 normal) {
        const dvec3 p = dvec3(m * dvec4(dvec3(positions[i]), 1.0));
        const vec3 color = (i < colors.size() ? colors[i] : vec3(1.0F)) * tint;
        out.vertices.push_back({.position = vec3(p),
                                .normal = normal,
                                .color = color,
                                .uv = i < uvs.size() ? uvs[i] : vec2(0.0F)});
        if (!skin.empty()) {
            out.skin.push_back(skin[i]);
        }
    };
    const auto base_index = static_cast<u32>(out.vertices.size());
    const bool has_normals = normals.size() == positions.size();
    if (has_normals) {
        for (usize i = 0; i < positions.size(); ++i) {
            dvec3 n = normal_matrix * dvec3(normals[i]);
            const f64 length = glm::length(n);
            n = length > 1e-12 ? n / length : dvec3(0.0, 1.0, 0.0);
            add_vertex(static_cast<u32>(i), vec3(n));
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
                add_vertex(i, n);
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

/// Builds a rig: a joint for each node that something hangs on, and for those above it.
class RigBuilder {
public:
    RigBuilder(const fastgltf::Asset& asset, usize scene, const dmat4& root)
        : asset_(asset)
        , root_(root)
        , joint_of_(asset.nodes.size(), geometry::no_joint)
        , parent_(asset.nodes.size(), none)
        , in_scene_(asset.nodes.size(), false) {
        rig_.skeleton.root = mat4(root);
        std::vector<usize> open;
        for (const usize node : asset.scenes[scene].nodeIndices) {
            open.push_back(node);
        }
        while (!open.empty()) {
            const usize node = open.back();
            open.pop_back();
            if (in_scene_[node]) {
                continue; // no tree, so not glTF: what is there is taken once
            }
            in_scene_[node] = true;
            for (const usize child : asset.nodes[node].children) {
                if (!in_scene_[child]) {
                    parent_[child] = node;
                }
                open.push_back(child);
            }
        }
    }

    /// The joint that moves what hangs on `node` and is brought to its frame by `bind` (source
    /// units, source axes).
    Result<u32> bind(usize node, const dmat4& bind) {
        if (node >= in_scene_.size() || !in_scene_[node]) {
            return fail(ErrorCode::InvalidData, "a joint is not in the scene");
        }
        const u32 joint = joint_of(node);
        const mat4 inverse_bind(bind * glm::inverse(root_));
        std::vector<geometry::Joint>& joints = rig_.skeleton.joints;
        for (u32 j = 0; j < joints.size(); ++j) {
            if (bound_[j] && (j == joint || (copy_[j] && joints[j].parent == joint)) &&
                joints[j].inverse_bind == inverse_bind) {
                return j;
            }
        }
        u32 at = joint;
        if (bound_[joint]) {
            // Another skin has this one at another place: a joint of its own, moving along.
            at = static_cast<u32>(joints.size());
            joints.push_back({.name = joints[joint].name, .parent = joint, .rest = {}});
            bound_.push_back(false);
            copy_.push_back(true);
        }
        joints[at].inverse_bind = inverse_bind;
        bound_[at] = true;
        if (joints.size() > geometry::most_joints) {
            return fail(ErrorCode::Unsupported, "more than {} joints", geometry::most_joints);
        }
        return at;
    }

    /// The rig, with those animations that move it.
    Result<geometry::Rig> finish() {
        for (const fastgltf::Animation& animation : asset_.animations) {
            geometry::AnimationClip clip{.name = std::string(animation.name), .tracks = {}};
            for (const fastgltf::AnimationChannel& channel : animation.channels) {
                if (!channel.nodeIndex || channel.path == fastgltf::AnimationPath::Weights ||
                    joint_of_[*channel.nodeIndex] == geometry::no_joint) {
                    continue;
                }
                clip.tracks.push_back(read_track(animation, channel));
                if (!clip.tracks.back().times.empty()) {
                    clip.duration = std::max(clip.duration, clip.tracks.back().times.back());
                }
            }
            if (!clip.tracks.empty()) {
                rig_.clips.push_back(std::move(clip));
            }
        }
        if (auto checked = geometry::check(rig_); !checked) {
            return std::unexpected(std::move(checked.error()));
        }
        return std::move(rig_);
    }

private:
    static constexpr usize none = static_cast<usize>(-1);

    u32 joint_of(usize node) {
        if (joint_of_[node] != geometry::no_joint) {
            return joint_of_[node];
        }
        const u32 parent = parent_[node] == none ? geometry::no_joint : joint_of(parent_[node]);
        geometry::Joint joint{
            .name = std::string(asset_.nodes[node].name), .parent = parent, .rest = {}};
        if (const auto* trs = std::get_if<fastgltf::TRS>(&asset_.nodes[node].transform)) {
            const auto& t = trs->translation;
            const auto& r = trs->rotation;
            const auto& s = trs->scale;
            joint.rest = {.translation = vec3(t[0], t[1], t[2]),
                          .rotation = quat(r[3], r[0], r[1], r[2]),
                          .scale = vec3(s[0], s[1], s[2])};
        }
        joint_of_[node] = static_cast<u32>(rig_.skeleton.joints.size());
        rig_.skeleton.joints.push_back(std::move(joint));
        bound_.push_back(false);
        copy_.push_back(false);
        return joint_of_[node];
    }

    [[nodiscard]] geometry::AnimationTrack read_track(const fastgltf::Animation& animation,
                                                      const fastgltf::AnimationChannel& channel) {
        const fastgltf::AnimationSampler& sampler = animation.samplers[channel.samplerIndex];
        geometry::AnimationTrack track{
            .joint = joint_of_[*channel.nodeIndex], .times = {}, .values = {}};
        switch (sampler.interpolation) {
        case fastgltf::AnimationInterpolation::Linear:
            track.interpolation = geometry::Interpolation::Linear;
            break;
        case fastgltf::AnimationInterpolation::Step:
            track.interpolation = geometry::Interpolation::Step;
            break;
        case fastgltf::AnimationInterpolation::CubicSpline:
            track.interpolation = geometry::Interpolation::Cubic;
            break;
        }
        fastgltf::iterateAccessor<f32>(asset_, asset_.accessors[sampler.inputAccessor],
                                       [&](f32 t) { track.times.push_back(t); });
        const fastgltf::Accessor& output = asset_.accessors[sampler.outputAccessor];
        if (channel.path == fastgltf::AnimationPath::Rotation) {
            track.path = geometry::TrackPath::Rotation;
            if (output.type == fastgltf::AccessorType::Vec4) {
                fastgltf::iterateAccessor<glm::vec4>(
                    asset_, output, [&](glm::vec4 v) { track.values.push_back(v); });
            }
        } else {
            track.path = channel.path == fastgltf::AnimationPath::Scale
                             ? geometry::TrackPath::Scale
                             : geometry::TrackPath::Translation;
            for (const vec3 v : read_vec3(asset_, output)) {
                track.values.emplace_back(v, 0.0F);
            }
        }
        return track;
    }

    const fastgltf::Asset& asset_;
    dmat4 root_;
    geometry::Rig rig_;
    std::vector<u32> joint_of_; ///< by node
    std::vector<usize> parent_; ///< by node
    std::vector<bool> in_scene_;
    std::vector<bool> bound_; ///< by joint: its inverse_bind is in use
    std::vector<bool> copy_;  ///< by joint: made for a second bind of its parent
};

/// How `node`, whose place in the scene is `world`, is placed in a mesh that moves.
Result<Placement> place_moving(RigBuilder& rig, const fastgltf::Asset& asset, usize node,
                               const dmat4& root, const dmat4& world, vec3 color) {
    Placement at{.transform = root * world, .color = color, .moves = true};
    const auto& skin_index = asset.nodes[node].skinIndex;
    if (!skin_index) {
        auto joint = rig.bind(node, glm::inverse(world));
        if (!joint) {
            return std::unexpected(std::move(joint.error()));
        }
        at.joint = *joint;
        return at;
    }
    // A skin's mesh is where its joints are: its own node's place counts for nothing.
    at.transform = root;
    const fastgltf::Skin& skin = asset.skins[*skin_index];
    std::vector<dmat4> binds(skin.joints.size(), dmat4(1.0));
    if (skin.inverseBindMatrices) {
        const fastgltf::Accessor& accessor = asset.accessors[*skin.inverseBindMatrices];
        if (accessor.count < binds.size() || accessor.type != fastgltf::AccessorType::Mat4) {
            return fail(ErrorCode::InvalidData, "skin '{}' has too few inverse bind matrices",
                        skin.name);
        }
        for (usize j = 0; j < binds.size(); ++j) {
            binds[j] =
                to_glm(fastgltf::getAccessorElement<fastgltf::math::fmat4x4>(asset, accessor, j));
        }
    }
    for (usize j = 0; j < binds.size(); ++j) {
        auto joint = rig.bind(skin.joints[j], binds[j]);
        if (!joint) {
            return std::unexpected(std::move(joint.error()));
        }
        at.skin_joints.push_back(*joint);
    }
    if (at.skin_joints.empty()) {
        return fail(ErrorCode::InvalidData, "skin '{}' has no joints", skin.name);
    }
    return at;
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
                             const geometry::ImportedMeshDef& def, ImportStats* stats_out,
                             geometry::Rig* rig_out) {
    PLATO_PROFILE_ZONE("cook::import_gltf");
    if (auto valid = def.validate(); !valid) {
        return std::unexpected(std::move(valid.error()));
    }
    auto asset = def.animated ? load_asset(path,
                                           fastgltf::Options::LoadExternalBuffers |
                                               fastgltf::Options::DecomposeNodeMatrices,
                                           fastgltf::Category::All)
                              : load_asset(path, fastgltf::Options::LoadExternalBuffers,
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
    geometry::Rig moving;
    if (def.animated) {
        if (asset->scenes.empty()) {
            return fail(ErrorCode::InvalidData, "{}: an animated mesh needs a scene",
                        path.string());
        }
        const usize scene = asset->defaultScene.value_or(0);
        RigBuilder builder(*asset, scene, root);
        Result<> failed;
        fastgltf::iterateSceneNodes(
            *asset, scene, fastgltf::math::fmat4x4(),
            [&](fastgltf::Node& node, const fastgltf::math::fmat4x4& world) {
                if (!failed || !node.meshIndex ||
                    (!def.mesh.empty() && asset->meshes[*node.meshIndex].name != def.mesh)) {
                    return;
                }
                ++stats.nodes;
                const auto index = static_cast<usize>(&node - asset->nodes.data());
                auto at = place_moving(builder, *asset, index, root, to_glm(world), def.color);
                failed = at ? append_mesh(mesh, *asset, asset->meshes[*node.meshIndex], *at, stats)
                            : std::unexpected(std::move(at.error()));
            });
        if (!failed) {
            return fail(failed.error().code, "{}: {}", path.string(), failed.error().message);
        }
        auto rig = builder.finish();
        if (!rig) {
            return fail(rig.error().code, "{}: {}", path.string(), rig.error().message);
        }
        moving = std::move(*rig);
        if (!def.mesh.empty() && mesh.indices.empty()) {
            return fail(ErrorCode::NotFound, "{}: no mesh '{}' in the scene (the file has: {})",
                        path.string(), def.mesh, mesh_names(*asset));
        }
    } else if (!def.mesh.empty()) {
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
        // The joints are where they were: from there, and back again.
        moving.skeleton.root = glm::translate(mat4(1.0F), -middle) * moving.skeleton.root;
        for (geometry::Joint& joint : moving.skeleton.joints) {
            joint.inverse_bind = joint.inverse_bind * glm::translate(mat4(1.0F), middle);
        }
    }
    if (stats_out != nullptr) {
        *stats_out = stats;
    }
    if (rig_out != nullptr) {
        *rig_out = std::move(moving);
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
