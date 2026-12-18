#include <plato/core/file.hpp>
#include <plato/core/profile.hpp>
#include <plato/geometry/mesh_file.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <system_error>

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

Result<> check_mesh(const MeshData& mesh) {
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

Result<std::vector<std::byte>> encode_mesh_file(const MeshData& mesh, u64 key) {
    PLATO_PROFILE_ZONE("geometry::encode_mesh_file");
    if (auto checked = check_mesh(mesh); !checked) {
        return std::unexpected(std::move(checked.error()));
    }
    const usize vertex_bound =
        meshopt_encodeVertexBufferBound(mesh.vertices.size(), sizeof(Vertex));
    const usize index_bound =
        meshopt_encodeIndexBufferBound(mesh.indices.size(), mesh.vertices.size());
    std::vector<std::byte> out(mesh_file_header_size + vertex_bound + index_bound);

    auto* body = reinterpret_cast<unsigned char*>(out.data() + mesh_file_header_size);
    const usize vertex_bytes = meshopt_encodeVertexBuffer(body, vertex_bound, mesh.vertices.data(),
                                                          mesh.vertices.size(), sizeof(Vertex));
    const usize index_bytes = meshopt_encodeIndexBuffer(body + vertex_bytes, index_bound,
                                                        mesh.indices.data(), mesh.indices.size());
    if (vertex_bytes == 0 || (index_bytes == 0 && !mesh.indices.empty())) {
        return fail(ErrorCode::Unknown, "meshoptimizer could not encode the mesh");
    }
    out.resize(mesh_file_header_size + vertex_bytes + index_bytes);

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
    if (vertex_size != sizeof(Vertex)) {
        return fail(ErrorCode::InvalidData, ".pmesh vertices are {} bytes, not {}", vertex_size,
                    sizeof(Vertex));
    }
    if (info.index_count % 3 != 0) {
        return fail(ErrorCode::InvalidData, ".pmesh holds {} indices: not whole triangles",
                    info.index_count);
    }
    if (usize{info.vertex_bytes} + info.index_bytes != bytes.size() - mesh_file_header_size) {
        return fail(ErrorCode::InvalidData, ".pmesh is {} bytes; its header says {}", bytes.size(),
                    mesh_file_header_size + usize{info.vertex_bytes} + info.index_bytes);
    }
    return info;
}

Result<MeshFile> decode_mesh_file(std::span<const std::byte> bytes) {
    PLATO_PROFILE_ZONE("geometry::decode_mesh_file");
    auto info = read_mesh_file_info(bytes);
    if (!info) {
        return std::unexpected(std::move(info.error()));
    }
    MeshFile file{.info = *info, .mesh = {}};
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
    return file;
}

Result<> write_mesh_file(const std::filesystem::path& path, const MeshData& mesh, u64 key) {
    auto bytes = encode_mesh_file(mesh, key);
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
