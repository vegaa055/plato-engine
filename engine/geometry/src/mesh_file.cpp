#include <plato/core/file.hpp>
#include <plato/core/profile.hpp>
#include <plato/geometry/mesh_file.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <string>
#include <system_error>
#include <type_traits>

#include <meshoptimizer.h>

namespace plato::geometry {
namespace {

static_assert(std::endian::native == std::endian::little,
              "the .pmesh header is written as the memory holds it");

constexpr std::array<char, 4> magic = {'P', 'M', 'S', 'H'};

template <class T>
void put(std::vector<std::byte>& out, usize offset, const T& value) {
    std::memcpy(out.data() + offset, &value, sizeof(T));
}

template <class T>
T get(std::span<const std::byte> in, usize offset) {
    T value{};
    std::memcpy(&value, in.data() + offset, sizeof(T));
    return value;
}

/// Adds values to the end of a buffer, and takes them back out in the same order.
class Writer {
public:
    explicit Writer(std::vector<std::byte>& out)
        : out_(out) {}

    template <class T>
        requires std::is_trivially_copyable_v<T>
    void values(std::span<const T> from) {
        const auto bytes = std::as_bytes(from);
        out_.insert(out_.end(), bytes.begin(), bytes.end());
    }
    template <class T>
    void value(const T& from) {
        values(std::span(&from, 1));
    }
    void text(const std::string& from) {
        value(static_cast<u32>(from.size()));
        values(std::span<const char>(from));
    }

private:
    std::vector<std::byte>& out_;
};

class Reader {
public:
    explicit Reader(std::span<const std::byte> in)
        : in_(in) {}

    /// Whether everything so far was there, and nothing is left over.
    [[nodiscard]] bool done() const { return ok_ && in_.empty(); }
    [[nodiscard]] bool ok() const { return ok_; }

    template <class T>
        requires std::is_trivially_copyable_v<T>
    void values(std::vector<T>& to, usize count) {
        if (!ok_ || count > in_.size() / sizeof(T)) {
            ok_ = false;
            return;
        }
        to.resize(count);
        if (count > 0) {
            std::memcpy(to.data(), in_.data(), count * sizeof(T));
        }
        in_ = in_.subspan(count * sizeof(T));
    }
    template <class T>
    T value() {
        std::vector<T> one;
        values(one, 1);
        return one.empty() ? T{} : one.front();
    }
    std::string text() {
        std::vector<char> letters;
        values(letters, value<u32>());
        return {letters.begin(), letters.end()};
    }

private:
    std::span<const std::byte> in_;
    bool ok_ = true;
};

void write_rig(Writer& out, const Rig& rig) {
    out.value(rig.skeleton.root);
    out.value(static_cast<u32>(rig.skeleton.joints.size()));
    for (const Joint& joint : rig.skeleton.joints) {
        out.text(joint.name);
        out.value(joint.parent);
        out.value(joint.rest);
        out.value(joint.inverse_bind);
    }
    out.value(static_cast<u32>(rig.clips.size()));
    for (const AnimationClip& clip : rig.clips) {
        out.text(clip.name);
        out.value(clip.duration);
        out.value(static_cast<u32>(clip.tracks.size()));
        for (const AnimationTrack& track : clip.tracks) {
            out.value(track.joint);
            out.value(track.path);
            out.value(track.interpolation);
            out.value(static_cast<u32>(track.times.size()));
            out.value(static_cast<u32>(track.values.size()));
            out.values(std::span<const f32>(track.times));
            out.values(std::span<const vec4>(track.values));
        }
    }
}

Result<Rig> read_rig(std::span<const std::byte> bytes) {
    Reader in(bytes);
    Rig rig;
    rig.skeleton.root = in.value<mat4>();
    const auto joints = in.value<u32>();
    for (u32 j = 0; j < joints && in.ok(); ++j) {
        Joint& joint = rig.skeleton.joints.emplace_back();
        joint.name = in.text();
        joint.parent = in.value<u32>();
        joint.rest = in.value<JointPose>();
        joint.inverse_bind = in.value<mat4>();
    }
    const auto clips = in.value<u32>();
    for (u32 c = 0; c < clips && in.ok(); ++c) {
        AnimationClip& clip = rig.clips.emplace_back();
        clip.name = in.text();
        clip.duration = in.value<f32>();
        const auto tracks = in.value<u32>();
        for (u32 t = 0; t < tracks && in.ok(); ++t) {
            AnimationTrack& track = clip.tracks.emplace_back();
            track.joint = in.value<u32>();
            track.path = in.value<TrackPath>();
            track.interpolation = in.value<Interpolation>();
            const auto times = in.value<u32>();
            const auto values = in.value<u32>();
            in.values(track.times, times);
            in.values(track.values, values);
            if (track.path > TrackPath::Scale || track.interpolation > Interpolation::Cubic) {
                return fail(ErrorCode::InvalidData, ".pmesh rig data is damaged");
            }
        }
    }
    if (!in.done()) {
        return fail(ErrorCode::InvalidData, ".pmesh rig data is damaged");
    }
    if (auto checked = check(rig); !checked) {
        return fail(ErrorCode::InvalidData, ".pmesh rig: {}", checked.error().message);
    }
    return rig;
}

/// Whether levels and meshlets are of this mesh.
bool fits(const MeshDetail& detail, usize index_count) {
    const auto within = [](u32 first, u32 count, usize size) {
        return first <= size && count <= size - first;
    };
    return std::ranges::all_of(
               detail.levels,
               [&](const MeshLevel& level) {
                   return level.index_count % 3 == 0 &&
                          within(level.first_index, level.index_count, index_count) &&
                          within(level.first_meshlet, level.meshlet_count, detail.meshlets.size());
               }) &&
           std::ranges::all_of(detail.meshlets, [&](const Meshlet& meshlet) {
               return meshlet.index_count % 3 == 0 &&
                      within(meshlet.first_index, meshlet.index_count, index_count);
           });
}

/// Whether every joint that vertices follow is one of the rig's.
bool follows(const MeshData& mesh, const Rig& rig) {
    const usize joints = rig.skeleton.joints.size();
    return std::ranges::all_of(mesh.skin, [&](const SkinVertex& v) {
        return std::ranges::all_of(v.joints, [&](u8 j) { return j < joints; });
    });
}

Result<> check_mesh(const MeshData& mesh, const MeshDetail& detail, const Rig& rig) {
    if (!mesh.skin.empty() && mesh.skin.size() != mesh.vertices.size()) {
        return fail(ErrorCode::InvalidArgument, "{} vertices, but {} of them follow joints",
                    mesh.vertices.size(), mesh.skin.size());
    }
    if (auto checked = check(rig); !checked) {
        return checked;
    }
    if (!follows(mesh, rig)) {
        return fail(ErrorCode::InvalidArgument, "vertices follow joints past the rig's {}",
                    rig.skeleton.joints.size());
    }
    if (!fits(detail, mesh.indices.size())) {
        return fail(ErrorCode::InvalidArgument, "the levels or meshlets are not of this mesh");
    }
    if (mesh.indices.size() % 3 != 0) {
        return fail(ErrorCode::InvalidArgument, "{} indices: not whole triangles",
                    mesh.indices.size());
    }
    constexpr usize limit = std::numeric_limits<u32>::max() / 64;
    if (mesh.vertices.size() > limit || mesh.indices.size() > limit) {
        return fail(ErrorCode::InvalidArgument, "{} vertices and {} indices: too many to cook",
                    mesh.vertices.size(), mesh.indices.size());
    }
    if (!std::ranges::all_of(mesh.indices, [&](u32 i) { return i < mesh.vertices.size(); })) {
        return fail(ErrorCode::InvalidArgument, "an index points past the {} vertices",
                    mesh.vertices.size());
    }
    return {};
}

} // namespace

Result<std::vector<std::byte>> encode_mesh_file(const MeshData& mesh, u64 key,
                                                const MeshDetail& detail, const Rig& rig) {
    PLATO_PROFILE_ZONE("geometry::encode_mesh_file");
    if (auto checked = check_mesh(mesh, detail, rig); !checked) {
        return std::unexpected(std::move(checked.error()));
    }
    const usize vertex_bound =
        meshopt_encodeVertexBufferBound(mesh.vertices.size(), sizeof(Vertex));
    const usize index_bound =
        meshopt_encodeIndexBufferBound(mesh.indices.size(), mesh.vertices.size());
    const usize skin_bound =
        mesh.skin.empty() ? 0
                          : meshopt_encodeVertexBufferBound(mesh.skin.size(), sizeof(SkinVertex));
    std::vector<std::byte> out(mesh_file_header_size + vertex_bound + index_bound + skin_bound);

    auto* body = reinterpret_cast<unsigned char*>(out.data() + mesh_file_header_size);
    const usize vertex_bytes = meshopt_encodeVertexBuffer(body, vertex_bound, mesh.vertices.data(),
                                                          mesh.vertices.size(), sizeof(Vertex));
    const usize index_bytes = meshopt_encodeIndexBuffer(body + vertex_bytes, index_bound,
                                                        mesh.indices.data(), mesh.indices.size());
    if (vertex_bytes == 0 || (index_bytes == 0 && !mesh.indices.empty())) {
        return fail(ErrorCode::Unknown, "meshoptimizer could not encode the mesh");
    }
    const usize skin_bytes =
        mesh.skin.empty()
            ? 0
            : meshopt_encodeVertexBuffer(body + vertex_bytes + index_bytes, skin_bound,
                                         mesh.skin.data(), mesh.skin.size(), sizeof(SkinVertex));
    out.resize(mesh_file_header_size + vertex_bytes + index_bytes + skin_bytes);
    Writer more(out);
    more.values(std::span<const MeshLevel>(detail.levels));
    more.values(std::span<const Meshlet>(detail.meshlets));
    const usize before_rig = out.size();
    if (!rig.empty()) {
        write_rig(more, rig);
    }

    const Bounds box = bounds(mesh);
    std::memcpy(out.data(), magic.data(), magic.size());
    put(out, 4, mesh_file_version);
    put(out, 6, u16{0});
    put(out, 8, key);
    put(out, 16, static_cast<u32>(mesh.vertices.size()));
    put(out, 20, static_cast<u32>(mesh.indices.size()));
    put(out, 24, static_cast<u32>(sizeof(Vertex)));
    put(out, 28, static_cast<u32>(vertex_bytes));
    put(out, 32, static_cast<u32>(index_bytes));
    put(out, 36, box.min);
    put(out, 48, box.max);
    put(out, 60, box.radius);
    put(out, 64, static_cast<u32>(skin_bytes));
    put(out, 68, static_cast<u32>(detail.levels.size()));
    put(out, 72, static_cast<u32>(detail.meshlets.size()));
    put(out, 76, static_cast<u32>(out.size() - before_rig));
    return out;
}

Result<MeshFileInfo> read_mesh_file_info(std::span<const std::byte> bytes) {
    if (bytes.size() < mesh_file_header_size ||
        std::memcmp(bytes.data(), magic.data(), magic.size()) != 0) {
        return fail(ErrorCode::InvalidData, "not a .pmesh file");
    }
    MeshFileInfo info;
    info.version = get<u16>(bytes, 4);
    if (info.version != mesh_file_version) {
        return fail(ErrorCode::InvalidData, ".pmesh version {}; this build reads version {}",
                    info.version, mesh_file_version);
    }
    info.key = get<u64>(bytes, 8);
    info.vertex_count = get<u32>(bytes, 16);
    info.index_count = get<u32>(bytes, 20);
    const auto vertex_size = get<u32>(bytes, 24);
    info.vertex_bytes = get<u32>(bytes, 28);
    info.index_bytes = get<u32>(bytes, 32);
    info.bounds.min = get<vec3>(bytes, 36);
    info.bounds.max = get<vec3>(bytes, 48);
    info.bounds.radius = get<f32>(bytes, 60);
    info.skin_bytes = get<u32>(bytes, 64);
    info.level_count = get<u32>(bytes, 68);
    info.meshlet_count = get<u32>(bytes, 72);
    info.rig_bytes = get<u32>(bytes, 76);
    if (vertex_size != sizeof(Vertex)) {
        return fail(ErrorCode::InvalidData, ".pmesh vertices are {} bytes, not {}", vertex_size,
                    sizeof(Vertex));
    }
    if (info.index_count % 3 != 0) {
        return fail(ErrorCode::InvalidData, ".pmesh holds {} indices: not whole triangles",
                    info.index_count);
    }
    const usize expected = mesh_file_header_size + info.vertex_bytes + info.index_bytes +
                           info.skin_bytes + usize{info.level_count} * sizeof(MeshLevel) +
                           usize{info.meshlet_count} * sizeof(Meshlet) + info.rig_bytes;
    if (expected != bytes.size()) {
        return fail(ErrorCode::InvalidData, ".pmesh is {} bytes; its header says {}", bytes.size(),
                    expected);
    }
    return info;
}

Result<MeshFile> decode_mesh_file(std::span<const std::byte> bytes) {
    PLATO_PROFILE_ZONE("geometry::decode_mesh_file");
    auto info = read_mesh_file_info(bytes);
    if (!info) {
        return std::unexpected(std::move(info.error()));
    }
    MeshFile file{.info = *info, .mesh = {}, .detail = {}, .rig = {}};
    file.mesh.vertices.resize(info->vertex_count);
    file.mesh.indices.resize(info->index_count);
    const auto* body = reinterpret_cast<const unsigned char*>(bytes.data() + mesh_file_header_size);
    if (meshopt_decodeVertexBuffer(file.mesh.vertices.data(), info->vertex_count, sizeof(Vertex),
                                   body, info->vertex_bytes) != 0) {
        return fail(ErrorCode::InvalidData, ".pmesh vertex data is damaged");
    }
    if (info->index_count > 0 &&
        meshopt_decodeIndexBuffer(file.mesh.indices.data(), info->index_count, sizeof(u32),
                                  body + info->vertex_bytes, info->index_bytes) != 0) {
        return fail(ErrorCode::InvalidData, ".pmesh index data is damaged");
    }
    if (!std::ranges::all_of(file.mesh.indices,
                             [&](u32 i) { return i < file.mesh.vertices.size(); })) {
        return fail(ErrorCode::InvalidData, ".pmesh indices point past its {} vertices",
                    file.mesh.vertices.size());
    }
    if (info->skin_bytes > 0) {
        file.mesh.skin.resize(info->vertex_count);
        if (meshopt_decodeVertexBuffer(
                file.mesh.skin.data(), info->vertex_count, sizeof(SkinVertex),
                body + info->vertex_bytes + info->index_bytes, info->skin_bytes) != 0) {
            return fail(ErrorCode::InvalidData, ".pmesh skin data is damaged");
        }
    }
    const usize rig_at = bytes.size() - info->rig_bytes;
    const usize detail_size =
        usize{info->level_count} * sizeof(MeshLevel) + usize{info->meshlet_count} * sizeof(Meshlet);
    Reader more(bytes.subspan(rig_at - detail_size, detail_size));
    more.values(file.detail.levels, info->level_count);
    more.values(file.detail.meshlets, info->meshlet_count);
    if (!more.done() || !fits(file.detail, file.mesh.indices.size())) {
        return fail(ErrorCode::InvalidData, ".pmesh levels or meshlets are damaged");
    }
    if (info->rig_bytes > 0) {
        auto rig = read_rig(bytes.subspan(rig_at));
        if (!rig) {
            return std::unexpected(std::move(rig.error()));
        }
        file.rig = std::move(*rig);
    }
    if (!follows(file.mesh, file.rig)) {
        return fail(ErrorCode::InvalidData, ".pmesh vertices follow joints past its {}",
                    file.rig.skeleton.joints.size());
    }
    return file;
}

MeshData MeshFile::full_mesh() const {
    MeshData full = mesh;
    if (!detail.levels.empty()) {
        const MeshLevel& level = detail.levels.front();
        full.indices.assign(mesh.indices.begin() + level.first_index,
                            mesh.indices.begin() + level.first_index + level.index_count);
    }
    return full;
}

Result<> write_mesh_file(const std::filesystem::path& path, const MeshData& mesh, u64 key,
                         const MeshDetail& detail, const Rig& rig) {
    auto bytes = encode_mesh_file(mesh, key, detail, rig);
    if (!bytes) {
        return std::unexpected(std::move(bytes.error()));
    }
    if (path.has_parent_path()) {
        std::error_code error;
        std::filesystem::create_directories(path.parent_path(), error);
        if (error) {
            return fail(ErrorCode::IoError, "cannot make {}: {}", path.parent_path().string(),
                        error.message());
        }
    }
    return files::write_bytes(path, *bytes);
}

Result<MeshFile> read_mesh_file(const std::filesystem::path& path) {
    auto bytes = files::read_bytes(path);
    if (!bytes) {
        return std::unexpected(std::move(bytes.error()));
    }
    auto file = decode_mesh_file(*bytes);
    if (!file) {
        return fail(file.error().code, "{}: {}", path.string(), file.error().message);
    }
    return file;
}

} // namespace plato::geometry
