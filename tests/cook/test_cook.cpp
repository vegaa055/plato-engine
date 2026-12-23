// Asset import and cooking: glTF files into Plato meshes (fastgltf), and the cooker
// that turns plato.ImportedMesh definitions into .pmesh files and keeps them current.
#include <plato/assets/asset_registry.hpp>
#include <plato/cook/cook.hpp>
#include <plato/cook/gltf_import.hpp>
#include <plato/core/file.hpp>
#include <plato/core/id.hpp>
#include <plato/core/jobs.hpp>
#include <plato/geometry/primitives.hpp>
#include <plato/geometry/shape.hpp>
#include <plato/reflect/registry.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <string>
#include <vector>

using namespace plato;
using geometry::ImportedMeshDef;
using geometry::MeshData;
namespace fs = std::filesystem;

namespace {

class TempDir {
public:
    TempDir()
        : path_(fs::temp_directory_path() / ("plato_test_" + Uuid::generate().to_string())) {
        fs::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    [[nodiscard]] const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

// --- A small glTF writer: a .gltf with its buffer in a .bin beside it ---------------

enum class Mode : u8 { Points = 0, Lines = 1, Triangles = 4, Strip = 5, Fan = 6 };

struct Primitive {
    std::vector<vec3> positions;
    std::vector<vec3> normals; ///< empty: none
    std::vector<vec4> colors;  ///< empty: none
    std::vector<u32> indices;  ///< empty: drawn in order
    Mode mode = Mode::Triangles;
    std::optional<u32> material;
};

struct Mesh {
    std::string name;
    std::vector<Primitive> primitives;
};

struct Node {
    std::optional<u32> mesh;
    std::vector<u32> children = {};
    std::optional<std::array<f32, 16>> matrix = {}; ///< column-major
    vec3 translation{0.0F};
};

struct Gltf {
    std::vector<Mesh> meshes;
    std::vector<Node> nodes;
    std::vector<u32> roots;          ///< the scene's; empty with no_scene
    std::vector<vec4> materials;     ///< base colour factors
    std::string extensions_required; ///< a JSON array, or empty
    bool no_scene = false;
};

Primitive from_mesh(const MeshData& mesh, bool normals = true) {
    Primitive out;
    for (const geometry::Vertex& v : mesh.vertices) {
        out.positions.push_back(v.position);
        if (normals) {
            out.normals.push_back(v.normal);
        }
    }
    out.indices = mesh.indices;
    return out;
}

std::array<f32, 16> scale_matrix(vec3 s, vec3 t = vec3(0.0F)) {
    return {s.x, 0, 0, 0, 0, s.y, 0, 0, 0, 0, s.z, 0, t.x, t.y, t.z, 1};
}

/// Writes `name`.gltf and `name`.bin into `dir`; returns the .gltf's path.
fs::path write_gltf(const fs::path& dir, const std::string& name, const Gltf& gltf) {
    std::vector<std::byte> data;
    std::string views;
    std::string accessors;
    u32 view_count = 0;
    const auto add = [&](const void* bytes, usize size, u32 component, usize count,
                         const char* type, const std::string& extra = {}) {
        while (data.size() % 4 != 0) {
            data.push_back(std::byte{0});
        }
        const usize offset = data.size();
        data.resize(offset + size);
        std::memcpy(data.data() + offset, bytes, size);
        views += std::format(R"({}{{"buffer":0,"byteOffset":{},"byteLength":{}}})",
                             views.empty() ? "" : ",", offset, size);
        accessors +=
            std::format(R"({}{{"bufferView":{},"componentType":{},"count":{},"type":"{}"{}}})",
                        accessors.empty() ? "" : ",", view_count, component, count, type, extra);
        return view_count++;
    };
    std::string meshes;
    for (const Mesh& mesh : gltf.meshes) {
        std::string primitives;
        for (const Primitive& p : mesh.primitives) {
            vec3 lo(1e30F);
            vec3 hi(-1e30F);
            for (const vec3& position : p.positions) {
                lo = glm::min(lo, position);
                hi = glm::max(hi, position);
            }
            std::string attributes = std::format(
                R"("POSITION":{})", add(p.positions.data(), p.positions.size() * sizeof(vec3), 5126,
                                        p.positions.size(), "VEC3",
                                        std::format(R"(,"min":[{},{},{}],"max":[{},{},{}])", lo.x,
                                                    lo.y, lo.z, hi.x, hi.y, hi.z)));
            if (!p.normals.empty()) {
                attributes += std::format(R"(,"NORMAL":{})",
                                          add(p.normals.data(), p.normals.size() * sizeof(vec3),
                                              5126, p.normals.size(), "VEC3"));
            }
            if (!p.colors.empty()) {
                attributes += std::format(R"(,"COLOR_0":{})",
                                          add(p.colors.data(), p.colors.size() * sizeof(vec4), 5126,
                                              p.colors.size(), "VEC4"));
            }
            std::string fields = std::format(R"("attributes":{{{}}},"mode":{})", attributes,
                                             static_cast<u32>(p.mode));
            if (!p.indices.empty()) {
                fields += std::format(R"(,"indices":{})",
                                      add(p.indices.data(), p.indices.size() * sizeof(u32), 5125,
                                          p.indices.size(), "SCALAR"));
            }
            if (p.material) {
                fields += std::format(R"(,"material":{})", *p.material);
            }
            primitives += std::format("{}{{{}}}", primitives.empty() ? "" : ",", fields);
        }
        meshes += std::format(R"({}{{"name":"{}","primitives":[{}]}})", meshes.empty() ? "" : ",",
                              mesh.name, primitives);
    }
    const auto list = [](const std::vector<u32>& values) {
        std::string out;
        for (const u32 v : values) {
            out += std::format("{}{}", out.empty() ? "" : ",", v);
        }
        return out;
    };
    std::string nodes;
    for (const Node& node : gltf.nodes) {
        std::string fields;
        const auto field = [&](const std::string& text) {
            fields += (fields.empty() ? "" : ",") + text;
        };
        if (node.mesh) {
            field(std::format(R"("mesh":{})", *node.mesh));
        }
        if (!node.children.empty()) {
            field(std::format(R"("children":[{}])", list(node.children)));
        }
        if (node.matrix) {
            std::string values;
            for (const f32 v : *node.matrix) {
                values += std::format("{}{}", values.empty() ? "" : ",", v);
            }
            field(std::format(R"("matrix":[{}])", values));
        } else if (node.translation != vec3(0.0F)) {
            field(std::format(R"("translation":[{},{},{}])", node.translation.x, node.translation.y,
                              node.translation.z));
        }
        nodes += std::format("{}{{{}}}", nodes.empty() ? "" : ",", fields);
    }
    std::string materials;
    for (const vec4& color : gltf.materials) {
        materials +=
            std::format(R"({}{{"pbrMetallicRoughness":{{"baseColorFactor":[{},{},{},{}]}}}})",
                        materials.empty() ? "" : ",", color.x, color.y, color.z, color.w);
    }
    std::string json = std::format(
        R"({{"asset":{{"version":"2.0"}},"buffers":[{{"uri":"{}.bin","byteLength":{}}}],)"
        R"("bufferViews":[{}],"accessors":[{}],"meshes":[{}])",
        name, data.size(), views, accessors, meshes);
    if (!nodes.empty()) {
        json += std::format(R"(,"nodes":[{}])", nodes);
    }
    if (!gltf.no_scene) {
        json += std::format(R"(,"scene":0,"scenes":[{{"nodes":[{}]}}])", list(gltf.roots));
    }
    if (!materials.empty()) {
        json += std::format(R"(,"materials":[{}])", materials);
    }
    if (!gltf.extensions_required.empty()) {
        json += std::format(R"(,"extensionsUsed":{0},"extensionsRequired":{0})",
                            gltf.extensions_required);
    }
    json += "}";
    REQUIRE(files::write_bytes(dir / (name + ".bin"), data));
    const fs::path path = dir / (name + ".gltf");
    REQUIRE(files::write_text(path, json));
    return path;
}

/// One mesh, placed once at the origin.
Gltf single(Primitive primitive, std::string name = "part") {
    Gltf gltf;
    gltf.meshes.push_back({.name = std::move(name), .primitives = {std::move(primitive)}});
    gltf.nodes.push_back({.mesh = 0});
    gltf.roots = {0};
    return gltf;
}

ImportedMeshDef def_for(std::string source) {
    ImportedMeshDef def;
    def.source = std::move(source);
    return def;
}

vec3 face_normal(const MeshData& mesh, usize triangle) {
    const vec3& a = mesh.vertices[mesh.indices[triangle * 3]].position;
    const vec3& b = mesh.vertices[mesh.indices[(triangle * 3) + 1]].position;
    const vec3& c = mesh.vertices[mesh.indices[(triangle * 3) + 2]].position;
    return glm::normalize(glm::cross(b - a, c - a));
}

} // namespace

TEST_CASE("a glTF mesh imports with its triangles, normals and volume") {
    const TempDir dir;
    const MeshData box = geometry::make_box(vec3(2.0F, 1.0F, 1.0F), vec3(1.0F));
    const fs::path path = write_gltf(dir.path(), "box", single(from_mesh(box)));

    cook::ImportStats stats;
    const auto mesh = cook::import_gltf(path, def_for("box.gltf"), &stats);
    REQUIRE(mesh);
    CHECK(mesh->triangle_count() == box.triangle_count());
    CHECK(geometry::signed_volume(*mesh) == doctest::Approx(2.0));
    CHECK(geometry::is_closed(*mesh));
    CHECK(stats.nodes == 1);
    CHECK(stats.primitives == 1);
    CHECK(stats.flat_primitives == 0);
    for (usize i = 0; i < mesh->vertices.size(); ++i) {
        CHECK(mesh->vertices[i].normal == box.vertices[i].normal);
        CHECK(mesh->vertices[i].color == vec3(1.0F)); // no material, no COLOR_0
    }

    // Not there, or not glTF: errors, not crashes.
    CHECK(!cook::import_gltf(dir.path() / "missing.gltf", def_for("missing.gltf")));
    REQUIRE(files::write_text(dir.path() / "junk.gltf", "{ not json"));
    CHECK(!cook::import_gltf(dir.path() / "junk.gltf", def_for("junk.gltf")));
}

TEST_CASE("strips and fans become triangle lists that face the same way") {
    const TempDir dir;
    // A unit square facing +z, as a strip (0 1 2 3 zig-zag) and as a fan around its centre.
    Primitive strip;
    strip.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}};
    strip.normals.assign(4, vec3(0, 0, 1));
    strip.mode = Mode::Strip;
    Primitive fan;
    fan.positions = {{0.5F, 0.5F, 0}, {0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, {0, 0, 0}};
    fan.normals.assign(6, vec3(0, 0, 1));
    fan.mode = Mode::Fan;
    Gltf gltf;
    gltf.meshes.push_back({.name = "strip", .primitives = {strip}});
    gltf.meshes.push_back({.name = "fan", .primitives = {fan}});
    gltf.no_scene = true; // every mesh, as it is
    const fs::path path = write_gltf(dir.path(), "faces", gltf);

    const auto mesh = cook::import_gltf(path, def_for("faces.gltf"));
    REQUIRE(mesh);
    CHECK(mesh->triangle_count() == 2 + 4);
    for (usize t = 0; t < mesh->triangle_count(); ++t) {
        CHECK(face_normal(*mesh, t).z == doctest::Approx(1.0F));
    }
}

TEST_CASE("points and lines are skipped; a mesh of nothing else is an error") {
    const TempDir dir;
    Primitive lines;
    lines.positions = {{0, 0, 0}, {1, 0, 0}};
    lines.mode = Mode::Lines;
    Gltf gltf = single(from_mesh(geometry::make_box(vec3(1.0F), vec3(1.0F))));
    gltf.meshes[0].primitives.push_back(lines);
    cook::ImportStats stats;
    const auto mesh =
        cook::import_gltf(write_gltf(dir.path(), "mixed", gltf), def_for("mixed.gltf"), &stats);
    REQUIRE(mesh);
    CHECK(mesh->triangle_count() == 12);
    CHECK(stats.skipped_primitives == 1);

    CHECK(
        !cook::import_gltf(write_gltf(dir.path(), "lines", single(lines)), def_for("lines.gltf")));
}

TEST_CASE("a primitive without normals is shaded flat") {
    const TempDir dir;
    const MeshData box = geometry::make_box(vec3(1.0F), vec3(1.0F));
    cook::ImportStats stats;
    const auto mesh =
        cook::import_gltf(write_gltf(dir.path(), "bare", single(from_mesh(box, false))),
                          def_for("bare.gltf"), &stats);
    REQUIRE(mesh);
    CHECK(stats.flat_primitives == 1);
    CHECK(mesh->vertices.size() == mesh->indices.size()); // a corner per triangle
    for (usize t = 0; t < mesh->triangle_count(); ++t) {
        const vec3 n = face_normal(*mesh, t);
        for (usize corner = 0; corner < 3; ++corner) {
            CHECK(glm::length(mesh->vertices[mesh->indices[(t * 3) + corner]].normal - n) < 1e-5F);
        }
    }
    CHECK(geometry::signed_volume(*mesh) == doctest::Approx(1.0));
}

TEST_CASE("node transforms place meshes; a mirror keeps them facing out") {
    const TempDir dir;
    const MeshData box = geometry::make_box(vec3(1.0F), vec3(1.0F));
    Gltf gltf;
    gltf.meshes.push_back({.name = "box", .primitives = {from_mesh(box)}});
    // A parent moved +10 in y, holding the box twice: once moved -5 in x, once mirrored
    // in x and moved +5 (with a stretch in z, so normals need the inverse transpose).
    gltf.nodes.push_back({.mesh = std::nullopt, .children = {1, 2}, .translation = {0, 10, 0}});
    gltf.nodes.push_back({.mesh = 0, .translation = {-5, 0, 0}});
    gltf.nodes.push_back({.mesh = 0, .matrix = scale_matrix({-1, 1, 3}, {5, 0, 0})});
    gltf.roots = {0};
    cook::ImportStats stats;
    const auto mesh =
        cook::import_gltf(write_gltf(dir.path(), "placed", gltf), def_for("placed.gltf"), &stats);
    REQUIRE(mesh);
    CHECK(stats.nodes == 2);
    CHECK(mesh->triangle_count() == 24);
    const geometry::Bounds b = geometry::bounds(*mesh);
    CHECK(b.min.x == doctest::Approx(-5.5F));
    CHECK(b.max.x == doctest::Approx(5.5F));
    CHECK(b.min.y == doctest::Approx(9.5F));
    CHECK(b.max.z == doctest::Approx(1.5F));
    CHECK(geometry::signed_volume(*mesh) == doctest::Approx(1.0 + 3.0));
    // Normals stay unit length and agree with the faces they shade.
    for (usize t = 0; t < mesh->triangle_count(); ++t) {
        const vec3 n = mesh->vertices[mesh->indices[t * 3]].normal;
        CHECK(glm::length(n) == doctest::Approx(1.0F));
        CHECK(glm::dot(n, face_normal(*mesh, t)) == doctest::Approx(1.0F));
    }

    // centre moves the middle of it all to the origin.
    ImportedMeshDef centred = def_for("placed.gltf");
    centred.center = true;
    const auto moved = cook::import_gltf(dir.path() / "placed.gltf", centred);
    REQUIRE(moved);
    const geometry::Bounds mb = geometry::bounds(*moved);
    CHECK(glm::length((mb.min + mb.max) * 0.5F) < 1e-4F);
}

TEST_CASE("scale, a z-up source and colours are applied") {
    const TempDir dir;
    Primitive tall = from_mesh(geometry::make_box(vec3(1.0F, 2.0F, 4.0F), vec3(1.0F)));
    tall.colors.assign(tall.positions.size(), vec4(0.5F, 1.0F, 1.0F, 1.0F));
    tall.material = 0;
    Gltf gltf = single(tall);
    gltf.materials = {vec4(1.0F, 0.5F, 1.0F, 1.0F)};
    const fs::path path = write_gltf(dir.path(), "tall", gltf);

    ImportedMeshDef def = def_for("tall.gltf");
    def.up = "z";
    def.scale = 0.5F;
    def.color = vec3(1.0F, 1.0F, 0.25F);
    const auto mesh = cook::import_gltf(path, def);
    REQUIRE(mesh);
    const geometry::Bounds b = geometry::bounds(*mesh);
    CHECK(b.max.y - b.min.y == doctest::Approx(2.0F)); // z (4) became up, halved
    CHECK(b.max.z - b.min.z == doctest::Approx(1.0F)); // y (2), halved
    CHECK(geometry::signed_volume(*mesh) == doctest::Approx(8.0 * 0.125));
    // COLOR_0 x baseColorFactor x the definition's colour.
    CHECK(mesh->vertices[0].color.x == doctest::Approx(0.5F));
    CHECK(mesh->vertices[0].color.y == doctest::Approx(0.5F));
    CHECK(mesh->vertices[0].color.z == doctest::Approx(0.25F));
}

TEST_CASE("one mesh can be picked by name") {
    const TempDir dir;
    Gltf gltf;
    gltf.meshes.push_back(
        {.name = "small", .primitives = {from_mesh(geometry::make_box(vec3(1.0F), vec3(1.0F)))}});
    gltf.meshes.push_back(
        {.name = "big", .primitives = {from_mesh(geometry::make_box(vec3(2.0F), vec3(1.0F)))}});
    gltf.nodes.push_back({.mesh = 0, .translation = {100, 0, 0}});
    gltf.nodes.push_back({.mesh = 1, .translation = {100, 0, 0}});
    gltf.roots = {0, 1};
    const fs::path path = write_gltf(dir.path(), "two", gltf);

    ImportedMeshDef def = def_for("two.gltf");
    const auto both = cook::import_gltf(path, def);
    REQUIRE(both);
    CHECK(geometry::signed_volume(*both) == doctest::Approx(9.0));

    def.mesh = "big";
    cook::ImportStats stats;
    const auto big = cook::import_gltf(path, def, &stats);
    REQUIRE(big);
    CHECK(geometry::signed_volume(*big) == doctest::Approx(8.0));
    CHECK(geometry::bounds(*big).max.x == doctest::Approx(1.0F)); // its own frame, unplaced
    CHECK(stats.nodes == 0);

    def.mesh = "medium";
    const auto missing = cook::import_gltf(path, def);
    REQUIRE(!missing);
    CHECK(missing.error().message.find("medium") != std::string::npos);
}

TEST_CASE("compressed glTF files are refused with a reason") {
    const TempDir dir;
    Gltf gltf = single(from_mesh(geometry::make_box(vec3(1.0F), vec3(1.0F))));
    gltf.extensions_required = R"(["KHR_draco_mesh_compression"])";
    const auto mesh =
        cook::import_gltf(write_gltf(dir.path(), "draco", gltf), def_for("draco.gltf"));
    REQUIRE(!mesh);
    CHECK(mesh.error().message.find("draco") != std::string::npos);
}

TEST_CASE("the sandbox's station imports whole and closed") {
    const fs::path path = fs::path(PLATO_ASSET_ROOT) / "sandbox" / "models" / "station.glb";
    REQUIRE(fs::exists(path));
    ImportedMeshDef def = def_for("station.glb");
    cook::ImportStats stats;
    const auto mesh = cook::import_gltf(path, def, &stats);
    REQUIRE(mesh);
    CHECK(stats.nodes >= 10);
    CHECK(stats.primitives >= 10);
    CHECK(stats.flat_primitives >= 1); // the docking module has no normals
    CHECK(geometry::signed_volume(*mesh) > 0.0);
    const geometry::Bounds b = geometry::bounds(*mesh);
    CHECK(b.radius > 10.0F);
    CHECK(b.radius < 40.0F);
    const auto sources = cook::source_files(path);
    REQUIRE(sources);
    CHECK(sources->size() == 1); // a .glb holds its own buffer
}

TEST_CASE("the cook key follows every setting and the source bytes") {
    const TempDir dir;
    const fs::path path = write_gltf(dir.path(), "box",
                                     single(from_mesh(geometry::make_box(vec3(1.0F), vec3(1.0F)))));
    const fs::path definition = dir.path() / "box.mesh.json";
    const auto sources = cook::source_files(path);
    REQUIRE(sources);
    REQUIRE(sources->size() == 2);
    CHECK((*sources)[1].filename() == "box.bin");

    const ImportedMeshDef base = def_for("box.gltf");
    CHECK(cook::source_path(base, definition) == path);
    const auto key = cook::cook_key(base, definition);
    REQUIRE(key);
    CHECK(*cook::cook_key(base, definition) == *key); // stable

    std::vector<ImportedMeshDef> changed(9, base);
    changed[0].mesh = "box";
    changed[1].scale = 2.0F;
    changed[2].up = "z";
    changed[3].center = true;
    changed[4].flat = true;
    changed[5].color = vec3(0.5F);
    changed[6].optimize = false;
    changed[7].simplify = 0.5F;
    changed[8].simplify_error = 0.02F;
    std::vector<u64> keys{*key};
    for (const ImportedMeshDef& def : changed) {
        const auto k = cook::cook_key(def, definition);
        REQUIRE(k);
        keys.push_back(*k);
    }
    std::ranges::sort(keys);
    CHECK(std::ranges::adjacent_find(keys) == keys.end()); // all different

    // A byte of the buffer changed: a new key. Missing: an error.
    auto bin = files::read_bytes(dir.path() / "box.bin");
    REQUIRE(bin);
    (*bin)[5] ^= std::byte{1};
    REQUIRE(files::write_bytes(dir.path() / "box.bin", *bin));
    const auto edited = cook::cook_key(base, definition);
    REQUIRE(edited);
    CHECK(*edited != *key);
    fs::remove(dir.path() / "box.bin");
    CHECK(!cook::cook_key(base, definition));
}

TEST_CASE("cooking a mesh simplifies, flattens and optimises it as asked") {
    const TempDir dir;
    write_gltf(dir.path(), "ball",
               single(from_mesh(geometry::make_uv_sphere(vec3(2.0F), 64, 32, vec3(1.0F),
                                                         geometry::Shading::Smooth))));
    const fs::path definition = dir.path() / "ball.mesh.json";
    ImportedMeshDef def = def_for("ball.gltf");
    def.levels = 1; // no others among its triangles
    const auto plain = cook::cook_mesh(def, definition);
    REQUIRE(plain);
    CHECK(plain->key == *cook::cook_key(def, definition));
    CHECK(plain->optimize.acmr_after <= plain->optimize.acmr_before);

    def.simplify = 0.25F;
    def.simplify_error = 0.05F;
    def.flat = true;
    const auto reduced = cook::cook_mesh(def, definition);
    REQUIRE(reduced);
    CHECK(reduced->simplify.triangles_before == plain->mesh.triangle_count());
    CHECK(reduced->mesh.triangle_count() < plain->mesh.triangle_count() / 3);
    CHECK(reduced->mesh.vertices.size() > reduced->mesh.triangle_count()); // flat corners
    CHECK(geometry::signed_volume(reduced->mesh) ==
          doctest::Approx(geometry::signed_volume(plain->mesh)).epsilon(0.05));
}

TEST_CASE("load_or_cook cooks once, then reads the cooked file") {
    const TempDir dir;
    write_gltf(dir.path(), "box", single(from_mesh(geometry::make_box(vec3(1.0F), vec3(1.0F)))));
    const fs::path definition = dir.path() / "box.mesh.json";
    const fs::path cooked = cook::cooked_path(dir.path() / "cooked", "test.box");
    CHECK(cooked.filename() == "test.box.pmesh");
    ImportedMeshDef def = def_for("box.gltf");

    CHECK(!*cook::is_up_to_date(def, definition, cooked)); // nothing cooked yet
    const auto first = cook::load_or_cook(def, definition, cooked);
    REQUIRE(first);
    CHECK(first->cooked);
    CHECK(fs::exists(cooked));
    CHECK(*cook::is_up_to_date(def, definition, cooked));
    const auto second = cook::load_or_cook(def, definition, cooked);
    REQUIRE(second);
    CHECK(!second->cooked);
    CHECK(second->file.mesh.indices == first->file.mesh.indices);

    def.scale = 3.0F; // a setting changed: stale, so cooked again
    CHECK(!*cook::is_up_to_date(def, definition, cooked));
    const auto third = cook::load_or_cook(def, definition, cooked);
    REQUIRE(third);
    CHECK(third->cooked);
    CHECK(geometry::signed_volume(third->file.mesh) == doctest::Approx(27.0));

    // A damaged cooked file is stale, not an error.
    REQUIRE(files::write_text(cooked, "not a mesh"));
    CHECK(!*cook::is_up_to_date(def, definition, cooked));
    const auto fixed = cook::load_or_cook(def, definition, cooked);
    REQUIRE(fixed);
    CHECK(fixed->cooked);
}

TEST_CASE("cook_assets cooks what changed and reports the rest") {
    const TempDir dir;
    const fs::path models = dir.path() / "models";
    fs::create_directories(models);
    write_gltf(models, "box", single(from_mesh(geometry::make_box(vec3(1.0F), vec3(1.0F)))));
    REQUIRE(files::write_text(models / "box.mesh.json",
                              R"({"$type": "plato.ImportedMesh@1", "$id": "test.meshes.box",)"
                              R"( "source": "box.gltf"})"));
    REQUIRE(files::write_text(models / "lost.mesh.json",
                              R"({"$type": "plato.ImportedMesh@1", "$id": "test.meshes.lost",)"
                              R"( "source": "nowhere.glb"})"));

    reflect::TypeRegistry types;
    REQUIRE(geometry::register_types(types));
    JobSystem jobs({.worker_threads = 1});
    auto registry = assets::AssetRegistry::create(
        {.types = &types, .jobs = &jobs, .root = dir.path(), .hot_reload = false});
    REQUIRE(registry);
    const fs::path out = dir.path() / "cooked";

    const auto status = [](const std::vector<cook::CookReport>& reports, std::string_view name) {
        const auto found = std::ranges::find(reports, name, &cook::CookReport::name);
        REQUIRE(found != reports.end());
        return found->status;
    };

    auto reports = cook::cook_assets(*registry, {.out = out});
    REQUIRE(reports.size() == 2);
    CHECK(status(reports, "test.meshes.box") == cook::CookStatus::Cooked);
    CHECK(status(reports, "test.meshes.lost") == cook::CookStatus::Failed);
    const auto lost = std::ranges::find(reports, "test.meshes.lost", &cook::CookReport::name);
    CHECK(lost->error.has_value());
    const auto box = std::ranges::find(reports, "test.meshes.box", &cook::CookReport::name);
    REQUIRE(box->cooked.has_value());
    CHECK(box->file_bytes == fs::file_size(out / "test.meshes.box.pmesh"));

    reports = cook::cook_assets(*registry, {.out = out});
    CHECK(status(reports, "test.meshes.box") == cook::CookStatus::UpToDate);

    // The source changed: a check reports it stale and writes nothing...
    write_gltf(models, "box", single(from_mesh(geometry::make_box(vec3(2.0F), vec3(1.0F)))));
    const auto before = fs::last_write_time(out / "test.meshes.box.pmesh");
    reports = cook::cook_assets(*registry, {.out = out, .check_only = true});
    CHECK(status(reports, "test.meshes.box") == cook::CookStatus::Stale);
    CHECK(fs::last_write_time(out / "test.meshes.box.pmesh") == before);
    // ...and a cook makes it again; force does so even when it is current.
    reports = cook::cook_assets(*registry, {.out = out});
    CHECK(status(reports, "test.meshes.box") == cook::CookStatus::Cooked);
    reports = cook::cook_assets(*registry, {.out = out, .force = true});
    CHECK(status(reports, "test.meshes.box") == cook::CookStatus::Cooked);
    const auto read = geometry::read_mesh_file(out / "test.meshes.box.pmesh");
    REQUIRE(read);
    CHECK(geometry::signed_volume(read->mesh) == doctest::Approx(8.0));

    CHECK(cook::to_string(cook::CookStatus::UpToDate) == "up to date");
}
