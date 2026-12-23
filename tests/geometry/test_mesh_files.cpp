// Meshes made ready to ship: optimisation and simplification (meshoptimizer), the .pmesh
// file the cooker writes, and the imported-mesh definition.
#include <plato/core/id.hpp>
#include <plato/geometry/imported_mesh.hpp>
#include <plato/geometry/mesh_file.hpp>
#include <plato/geometry/mesh_optimize.hpp>
#include <plato/geometry/primitives.hpp>
#include <plato/geometry/shape.hpp>
#include <plato/reflect/registry.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <random>
#include <vector>

using namespace plato;
using namespace plato::geometry;

namespace {

/// A triangle as its three corners, turned to start at the smallest: the same
/// triangle with the same winding compares equal however it is indexed.
std::array<f32, 9> canonical(const vec3& a, const vec3& b, const vec3& c) {
    const auto less = [](const vec3& x, const vec3& y) {
        return std::tie(x.x, x.y, x.z) < std::tie(y.x, y.y, y.z);
    };
    std::array<vec3, 3> corners{a, b, c};
    while (less(corners[1], corners[0]) || less(corners[2], corners[0])) {
        std::rotate(corners.begin(), corners.begin() + 1, corners.end());
    }
    return {corners[0].x, corners[0].y, corners[0].z, corners[1].x, corners[1].y,
            corners[1].z, corners[2].x, corners[2].y, corners[2].z};
}

/// Every triangle of the mesh, by position, sorted: equal for meshes with the same
/// surface whatever their vertex sharing or triangle order.
std::vector<std::array<f32, 9>> triangles(const MeshData& mesh) {
    std::vector<std::array<f32, 9>> out;
    for (usize t = 0; t < mesh.indices.size(); t += 3) {
        out.push_back(canonical(mesh.vertices[mesh.indices[t]].position,
                                mesh.vertices[mesh.indices[t + 1]].position,
                                mesh.vertices[mesh.indices[t + 2]].position));
    }
    std::ranges::sort(out);
    return out;
}

/// Each triangle with vertices of its own, in a shuffled order: what a careless
/// exporter writes.
MeshData unwelded_and_shuffled(const MeshData& mesh, u32 seed) {
    std::vector<usize> order(mesh.indices.size() / 3);
    for (usize t = 0; t < order.size(); ++t) {
        order[t] = t;
    }
    std::mt19937 random(seed);
    std::ranges::shuffle(order, random);
    MeshData out;
    for (const usize t : order) {
        for (usize corner = 0; corner < 3; ++corner) {
            out.indices.push_back(static_cast<u32>(out.vertices.size()));
            out.vertices.push_back(mesh.vertices[mesh.indices[(t * 3) + corner]]);
        }
    }
    return out;
}

bool same_vertex(const Vertex& a, const Vertex& b) {
    return a.position == b.position && a.normal == b.normal && a.color == b.color && a.uv == b.uv;
}

/// The same triangles by index, in the same order and winding, each possibly starting
/// at another of its corners.
bool same_triangles(const MeshData& a, const MeshData& b) {
    if (a.indices.size() != b.indices.size()) {
        return false;
    }
    for (usize t = 0; t < a.indices.size(); t += 3) {
        const std::array<u32, 3> x{a.indices[t], a.indices[t + 1], a.indices[t + 2]};
        bool found = false;
        for (usize turn = 0; turn < 3 && !found; ++turn) {
            found = x[turn] == b.indices[t] && x[(turn + 1) % 3] == b.indices[t + 1] &&
                    x[(turn + 2) % 3] == b.indices[t + 2];
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

class TempDir {
public:
    TempDir()
        : path_(std::filesystem::temp_directory_path() /
                ("plato_test_" + Uuid::generate().to_string())) {
        std::filesystem::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

} // namespace

TEST_CASE("optimize keeps every triangle, welds copies and helps the vertex cache") {
    const MeshData sphere =
        make_uv_sphere(vec3(2.0F), 48, 24, vec3(0.6F, 0.7F, 0.8F), Shading::Smooth);
    MeshData mesh = unwelded_and_shuffled(sphere, 7);
    const auto before = triangles(mesh);
    const f64 volume = signed_volume(mesh);

    const OptimizeStats stats = optimize(mesh);
    CHECK(stats.vertices_before == mesh.indices.size());
    CHECK(stats.vertices_after == mesh.vertices.size());
    CHECK(mesh.vertices.size() <= sphere.vertices.size()); // welded back together
    CHECK(stats.acmr_after < stats.acmr_before);
    CHECK(stats.acmr_after == doctest::Approx(average_cache_miss_ratio(mesh)));
    CHECK(stats.acmr_after < 1.0F); // most vertices come from the cache now

    CHECK(triangles(mesh) == before); // the same surface, winding included
    CHECK(signed_volume(mesh) == doctest::Approx(volume));
    CHECK(std::ranges::all_of(mesh.indices, [&](u32 i) { return i < mesh.vertices.size(); }));

    // A flat-shaded mesh keeps its corners apart: only exact copies weld.
    MeshData flat = make_uv_sphere(vec3(1.0F), 16, 8, vec3(1.0F), Shading::Smooth);
    geometry::flatten(flat);
    const usize corners = flat.vertices.size();
    const auto flat_before = triangles(flat);
    optimize(flat);
    CHECK(triangles(flat) == flat_before);
    CHECK(flat.vertices.size() <= corners);
    CHECK(flat.vertices.size() > corners / 3);

    MeshData empty;
    CHECK(optimize(empty).vertices_after == 0);
}

TEST_CASE("simplify keeps about the share asked for, and the shape") {
    MeshData mesh = make_uv_sphere(vec3(2.0F), 96, 48, vec3(1.0F), Shading::Smooth);
    const f64 volume = signed_volume(mesh);
    const usize triangle_count = mesh.triangle_count();

    const SimplifyStats stats = simplify(mesh, 0.25F, 0.05F);
    CHECK(stats.triangles_before == triangle_count);
    CHECK(stats.triangles_after == mesh.triangle_count());
    CHECK(mesh.triangle_count() <= (triangle_count / 4) + 16);
    CHECK(mesh.triangle_count() > triangle_count / 10);
    CHECK(stats.error <= 0.05F);
    CHECK(signed_volume(mesh) == doctest::Approx(volume).epsilon(0.05));
    CHECK(is_closed(mesh));
    // Compacted: no vertex left unused.
    std::vector<bool> used(mesh.vertices.size(), false);
    for (const u32 i : mesh.indices) {
        used.at(i) = true;
    }
    CHECK(std::ranges::all_of(used, [](bool u) { return u; }));

    // A ratio of 1 changes nothing.
    MeshData box = make_box(vec3(1.0F), vec3(1.0F));
    const auto box_before = triangles(box);
    CHECK(simplify(box, 1.0F, 0.01F).triangles_after == box.triangle_count());
    CHECK(triangles(box) == box_before);

    // A tight error budget wins over the ratio.
    MeshData tight = make_uv_sphere(vec3(2.0F), 96, 48, vec3(1.0F), Shading::Smooth);
    const SimplifyStats tight_stats = simplify(tight, 0.01F, 0.0005F);
    CHECK(tight_stats.triangles_after > triangle_count / 100);
    CHECK(tight_stats.error <= 0.0005F);
}

TEST_CASE(".pmesh files round trip exactly") {
    MeshData mesh =
        make_uv_sphere(vec3(1.0F, 2.0F, 3.0F), 32, 16, vec3(0.2F, 0.4F, 0.6F), Shading::Smooth);
    optimize(mesh);
    const u64 key = 0x0123'4567'89ab'cdefULL;
    const auto bytes = encode_mesh_file(mesh, key);
    REQUIRE(bytes);
    CHECK(bytes->size() < mesh.vertices.size() * sizeof(Vertex) + mesh.indices.size() * 4);

    const auto info = read_mesh_file_info(*bytes);
    REQUIRE(info);
    CHECK(info->version == mesh_file_version);
    CHECK(info->key == key);
    CHECK(info->vertex_count == mesh.vertices.size());
    CHECK(info->index_count == mesh.indices.size());
    CHECK(mesh_file_header_size + info->vertex_bytes + info->index_bytes == bytes->size());
    const Bounds expected = bounds(mesh);
    CHECK(info->bounds.min == expected.min);
    CHECK(info->bounds.max == expected.max);
    CHECK(info->bounds.radius == expected.radius);

    const auto file = decode_mesh_file(*bytes);
    REQUIRE(file);
    CHECK(file->info.key == key);
    // Vertices come back bit for bit; triangles too, though the index codec may start
    // each at another corner (the winding is kept).
    REQUIRE(file->mesh.vertices.size() == mesh.vertices.size());
    for (usize i = 0; i < mesh.vertices.size(); ++i) {
        CHECK(same_vertex(file->mesh.vertices[i], mesh.vertices[i]));
    }
    CHECK(same_triangles(file->mesh, mesh));

    // Through a file, into a folder that does not exist yet.
    const TempDir dir;
    const std::filesystem::path path = dir.path() / "cooked" / "sphere.pmesh";
    REQUIRE(write_mesh_file(path, mesh, key));
    const auto read = read_mesh_file(path);
    REQUIRE(read);
    CHECK(same_triangles(read->mesh, mesh));
    CHECK(!read_mesh_file(dir.path() / "missing.pmesh"));

    // Nothing to encode is fine; a mesh that is not whole triangles is not.
    const auto empty = encode_mesh_file(MeshData{}, 1);
    REQUIRE(empty);
    const auto empty_back = decode_mesh_file(*empty);
    REQUIRE(empty_back);
    CHECK(empty_back->mesh.vertices.empty());
    MeshData broken = mesh;
    broken.indices.pop_back();
    CHECK(!encode_mesh_file(broken, 1));
    broken = mesh;
    broken.indices[4] = static_cast<u32>(mesh.vertices.size());
    CHECK(!encode_mesh_file(broken, 1));
}

namespace {

/// A ball in several levels, with texture coordinates, joints and a clip.
struct Everything {
    MeshData mesh = make_icosphere(vec3(2.0F), 4, vec3(1.0F), Shading::Smooth);
    MeshDetail detail;
    Rig rig;

    Everything() {
        for (Vertex& v : mesh.vertices) {
            v.uv = vec2(v.position);
            const auto share = static_cast<u8>(std::clamp(v.position.y, 0.0F, 1.0F) * 255.0F);
            mesh.skin.push_back(
                {.joints = {0, 1, 0, 0}, .weights = {static_cast<u8>(255 - share), share, 0, 0}});
        }
        optimize(mesh);
        detail = build_detail(mesh);
        rig.skeleton.root = glm::scale(mat4(1.0F), vec3(3.0F));
        rig.skeleton.joints = {{.name = "base", .parent = no_joint, .rest = {}},
                               {.name = "top", .parent = 0, .rest = {.translation = vec3(1.0F)}}};
        rig.clips = {{.name = "nod",
                      .duration = 1.5F,
                      .tracks = {{.joint = 1,
                                  .path = TrackPath::Scale,
                                  .interpolation = Interpolation::Step,
                                  .times = {0.0F, 1.5F},
                                  .values = {vec4(1.0F), vec4(2.0F)}}}}};
    }
};

} // namespace

TEST_CASE(".pmesh files hold levels, meshlets, joints and clips") {
    const Everything all;
    REQUIRE(all.detail.levels.size() > 2);
    const auto bytes = encode_mesh_file(all.mesh, 9, all.detail, all.rig);
    REQUIRE(bytes);
    const auto file = decode_mesh_file(*bytes);
    REQUIRE_MESSAGE(file, (file ? "" : file.error().message));
    CHECK(same_triangles(file->mesh, all.mesh));
    REQUIRE(file->mesh.vertices.size() == all.mesh.vertices.size());
    CHECK(std::ranges::equal(file->mesh.vertices, all.mesh.vertices, same_vertex));
    REQUIRE(file->mesh.skin.size() == all.mesh.skin.size());
    CHECK(std::memcmp(file->mesh.skin.data(), all.mesh.skin.data(),
                      all.mesh.skin.size() * sizeof(SkinVertex)) == 0);
    REQUIRE(file->detail.levels.size() == all.detail.levels.size());
    CHECK(file->detail.levels.back().index_count == all.detail.levels.back().index_count);
    CHECK(file->detail.levels.back().error == all.detail.levels.back().error);
    REQUIRE(file->detail.meshlets.size() == all.detail.meshlets.size());
    CHECK(file->detail.meshlets.back().centre == all.detail.meshlets.back().centre);
    CHECK(file->full_mesh().indices.size() == all.detail.levels[0].index_count);

    REQUIRE(file->rig.skeleton.joints.size() == 2);
    CHECK(file->rig.skeleton.root == all.rig.skeleton.root);
    CHECK(file->rig.skeleton.joints[1].name == "top");
    CHECK(file->rig.skeleton.joints[1].parent == 0);
    CHECK(file->rig.skeleton.joints[1].rest.translation == vec3(1.0F));
    const AnimationClip* clip = file->rig.find_clip("nod");
    REQUIRE(clip != nullptr);
    CHECK(clip->duration == 1.5F);
    REQUIRE(clip->tracks.size() == 1);
    CHECK(clip->tracks[0].path == TrackPath::Scale);
    CHECK(clip->tracks[0].interpolation == Interpolation::Step);
    CHECK(clip->tracks[0].values == all.rig.clips[0].tracks[0].values);

    // Joints that are not there, or a skin of another size, are not written.
    Everything wrong;
    wrong.mesh.skin[5].joints[1] = 7;
    CHECK(!encode_mesh_file(wrong.mesh, 9, wrong.detail, wrong.rig));
    wrong = Everything();
    wrong.mesh.skin.pop_back();
    CHECK(!encode_mesh_file(wrong.mesh, 9, wrong.detail, wrong.rig));
}

TEST_CASE("damaged .pmesh files with everything in them are refused, or whole") {
    const Everything all;
    const auto good = encode_mesh_file(all.mesh, 9, all.detail, all.rig);
    REQUIRE(good);
    for (usize size = 0; size < good->size(); size += 997) {
        CHECK(!decode_mesh_file(std::span(*good).first(size)));
    }
    std::mt19937 random(11);
    u32 whole = 0;
    u32 wrong = 0;
    // Most rounds near the end, where the levels, meshlets and rig are.
    const usize tail = all.detail.meshlets.size() * sizeof(Meshlet) + 600;
    for (int round = 0; round < 1500; ++round) {
        std::vector<std::byte> bad = *good;
        const usize at =
            round % 4 == 0 ? 8 + random() % (bad.size() - 8) : bad.size() - 1 - random() % tail;
        bad[at] = std::byte{static_cast<u8>(random() & 0xFFU)};
        const auto file = decode_mesh_file(bad);
        if (!file) {
            continue;
        }
        ++whole;
        const usize vertices = file->mesh.vertices.size();
        const usize joints = file->rig.skeleton.joints.size();
        wrong += std::ranges::any_of(file->mesh.indices, [&](u32 i) { return i >= vertices; });
        wrong += std::ranges::any_of(file->mesh.skin, [&](const SkinVertex& s) {
            return std::ranges::any_of(s.joints, [&](u8 j) { return j >= joints; });
        });
        wrong += std::ranges::any_of(file->detail.meshlets, [&](const Meshlet& m) {
            return u64{m.first_index} + m.index_count > file->mesh.indices.size();
        });
        wrong += std::ranges::any_of(file->detail.levels, [&](const MeshLevel& l) {
            return u64{l.first_meshlet} + l.meshlet_count > file->detail.meshlets.size() ||
                   u64{l.first_index} + l.index_count > file->mesh.indices.size();
        });
        wrong += !check(file->rig);
    }
    CHECK(wrong == 0);
    CHECK(whole > 0);
}

TEST_CASE("damaged .pmesh files are refused, never trusted") {
    const MeshData mesh = make_box(vec3(1.0F, 2.0F, 3.0F), vec3(0.5F));
    const auto encoded = encode_mesh_file(mesh, 42);
    REQUIRE(encoded);
    const std::vector<std::byte>& good = *encoded;

    // Cut short anywhere: refused.
    for (usize size = 0; size < good.size(); size += 7) {
        CHECK(!decode_mesh_file(std::span(good).first(size)));
    }
    CHECK(!decode_mesh_file(std::span(good).first(good.size() - 1)));
    // A byte too many: refused too (the header says how long the file is).
    std::vector<std::byte> longer = good;
    longer.push_back(std::byte{0});
    CHECK(!decode_mesh_file(longer));

    std::vector<std::byte> bad = good;
    bad[0] = std::byte{'X'}; // not a .pmesh
    CHECK(!decode_mesh_file(bad));

    bad = good;
    bad[4] = std::byte{static_cast<u8>(mesh_file_version + 1)}; // from a newer build
    const auto newer = decode_mesh_file(bad);
    REQUIRE(!newer);
    CHECK(newer.error().message.find("version") != std::string::npos);

    // Scrambled payloads: an error or a valid mesh, never an index out of range.
    std::mt19937 random(3);
    for (int round = 0; round < 200; ++round) {
        bad = good;
        const usize at = mesh_file_header_size + (random() % (good.size() - mesh_file_header_size));
        bad[at] = std::byte{static_cast<u8>(random() & 0xFFU)};
        if (const auto decoded = decode_mesh_file(bad)) {
            CHECK(std::ranges::all_of(decoded->mesh.indices,
                                      [&](u32 i) { return i < decoded->mesh.vertices.size(); }));
        }
    }
}

TEST_CASE("imported mesh definitions: read from JSON, and checked") {
    reflect::TypeRegistry types;
    REQUIRE(register_types(types));
    const auto def = reflect::from_json<ImportedMeshDef>(types, R"({
        "$type": "plato.ImportedMesh@1",
        "source": "models/station.glb",
        "mesh": "Hull",
        "scale": 0.01,
        "up": "z",
        "center": true,
        "simplify": 0.5
    })");
    REQUIRE(def);
    CHECK(def->source == "models/station.glb");
    CHECK(def->mesh == "Hull");
    CHECK(def->scale == doctest::Approx(0.01F));
    CHECK(def->up == "z");
    CHECK(def->center);
    CHECK(!def->flat);
    CHECK(def->optimize); // defaults kept
    CHECK(def->simplify == doctest::Approx(0.5F));
    CHECK(def->simplify_error == ImportedMeshDef{}.simplify_error);

    const auto refused = [&](const char* fields) {
        return !reflect::from_json<ImportedMeshDef>(
            types, std::format(R"({{"$type": "plato.ImportedMesh@1", {}}})", fields));
    };
    CHECK(!refused(R"("source": "a.gltf")"));
    CHECK(refused(R"("source": "")"));
    CHECK(refused(R"("source": "model.obj")"));
    CHECK(refused(R"("source": "C:/models/a.glb")"));
    CHECK(refused(R"("source": "/models/a.glb")"));
    CHECK(refused(R"("source": "C:a.glb")"));
    CHECK(refused(R"("source": "\\models\\a.glb")"));
    CHECK(refused(R"("source": "a.glb", "scale": 0)"));
    CHECK(refused(R"("source": "a.glb", "up": "x")"));
    CHECK(refused(R"("source": "a.glb", "simplify": 0)"));
    CHECK(refused(R"("source": "a.glb", "simplify": 1.5)"));
    CHECK(refused(R"("source": "a.glb", "simplify_error": -1)"));
    CHECK(refused(R"("source": "a.glb", "color": [-1, 0, 0])"));
}
