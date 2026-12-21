// Voxels: palette-compressed chunks, volumes, ray casts, greedy meshing, generation.
#include <plato/core/jobs.hpp>
#include <plato/core/random.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/voxel/generator.hpp>
#include <plato/voxel/mesher.hpp>
#include <plato/voxel/meshing_queue.hpp>
#include <plato/voxel/voxel_body.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>

using namespace plato;
using namespace plato::voxel;

namespace {

const std::vector<vec3> palette_colors{vec3(0.0F), vec3(1, 0, 0), vec3(0, 1, 0), vec3(0, 0, 1),
                                       vec3(1, 1, 0)};

/// A neighbourhood holding just this chunk of the volume.
geometry::MeshData mesh_chunk(const VoxelVolume& volume, ivec3 chunk, bool greedy = true) {
    const auto around = ChunkNeighborhood::gather(volume, chunk);
    return greedy ? greedy_mesh(around, palette_colors, volume.voxel_size())
                  : naive_mesh(around, palette_colors, volume.voxel_size());
}

/// The volume enclosed by every chunk's mesh, each moved to its chunk's place.
f64 meshed_volume(const VoxelVolume& volume) {
    f64 total = 0.0;
    for (const auto& [chunk, entry] : volume.chunks()) {
        geometry::MeshData mesh = mesh_chunk(volume, chunk);
        const vec3 offset = vec3(chunk_origin(chunk)) * static_cast<f32>(volume.voxel_size());
        for (auto& vertex : mesh.vertices) {
            vertex.position += offset;
        }
        total += geometry::signed_volume(mesh);
    }
    return total;
}

VoxelBodyDef small_body() {
    VoxelBodyDef def;
    def.voxel_size = 0.5;
    def.radius = 9.0;
    def.seed = 42;
    def.roughness = 0.25;
    def.crust_depth = 1.0;
    def.types = {{.name = "regolith", .color = vec3(0.5F), .strength = 2e4},
                 {.name = "rock", .color = vec3(0.3F), .strength = 3e5},
                 {.name = "ice", .color = vec3(0.6F, 0.8F, 0.95F), .strength = 1e5}};
    def.surface = "regolith";
    def.interior = "rock";
    def.vein = "ice";
    def.vein_width = 0.12;
    return def;
}

} // namespace

TEST_CASE("palette widths are the powers of two that fit") {
    CHECK(bits_for(0) == 0);
    CHECK(bits_for(1) == 0);
    CHECK(bits_for(2) == 1);
    CHECK(bits_for(3) == 2);
    CHECK(bits_for(4) == 2);
    CHECK(bits_for(5) == 4);
    CHECK(bits_for(16) == 4);
    CHECK(bits_for(17) == 8);
    CHECK(bits_for(257) == 16);
    CHECK(bits_for(65536) == 16);
}

TEST_CASE("chunks of one type store no indices; more types widen them") {
    Chunk chunk;
    CHECK(chunk.uniform());
    CHECK(chunk.empty());
    CHECK(chunk.memory_bytes() < 16);
    CHECK(chunk.get({31, 31, 31}) == empty_voxel);

    CHECK(chunk.set({1, 2, 3}, 7));
    CHECK(!chunk.set({1, 2, 3}, 7)); // no change
    CHECK(chunk.bits_per_voxel() == 1);
    CHECK(chunk.memory_bytes() >= chunk_voxels / 8);
    CHECK(chunk.get({1, 2, 3}) == 7);
    CHECK(chunk.get({0, 2, 3}) == empty_voxel);
    CHECK(chunk.solid_count() == 1);

    // Up to 16 types: values survive each widening.
    for (VoxelId id = 1; id <= 15; ++id) {
        chunk.set({static_cast<i32>(id), 0, 0}, id);
    }
    CHECK(chunk.bits_per_voxel() == 4);
    CHECK(chunk.get({1, 2, 3}) == 7);
    for (VoxelId id = 1; id <= 15; ++id) {
        CHECK(chunk.get({static_cast<i32>(id), 0, 0}) == id);
    }
    chunk.set({16, 0, 0}, 300);
    CHECK(chunk.bits_per_voxel() == 8);
    CHECK(chunk.get({16, 0, 0}) == 300);
    CHECK(chunk.get({15, 0, 0}) == 15);
    CHECK(chunk.solid_count() == 17);

    // Removing types leaves unused entries; compact() drops them and narrows.
    for (i32 x = 2; x <= 16; ++x) {
        chunk.set({x, 0, 0}, empty_voxel);
    }
    CHECK(chunk.distinct() == 3); // empty, 7 and 1
    chunk.compact();
    CHECK(chunk.palette().size() == 3);
    CHECK(chunk.bits_per_voxel() == 2);
    CHECK(chunk.get({1, 2, 3}) == 7);
    CHECK(chunk.get({1, 0, 0}) == 1);
}

TEST_CASE("freed palette entries are reused, and a chunk filled by hand turns uniform") {
    Chunk chunk;
    chunk.set({0, 0, 0}, 5);
    chunk.set({0, 0, 0}, empty_voxel); // 5 is unused now
    chunk.set({0, 0, 0}, 9);           // takes its entry
    CHECK(chunk.palette().size() == 2);
    CHECK(chunk.get({0, 0, 0}) == 9);

    Chunk solid(3);
    CHECK(solid.uniform());
    CHECK(solid.solid_count() == chunk_voxels);
    solid.set({4, 4, 4}, 8);
    CHECK(!solid.uniform());
    solid.set({4, 4, 4}, 3);
    CHECK(solid.uniform()); // every voxel 3 again: back to no indices
    CHECK(solid.memory_bytes() < 16);
}

TEST_CASE("assign and decode round-trip any contents") {
    Pcg32 random(9);
    std::vector<VoxelId> voxels(chunk_voxels);
    for (VoxelId& id : voxels) {
        id = static_cast<VoxelId>(random.below(5)); // 5 ids: 4 bits
    }
    Chunk chunk;
    chunk.assign(voxels);
    CHECK(chunk.bits_per_voxel() == 4);
    std::vector<VoxelId> back(chunk_voxels);
    chunk.decode(back);
    CHECK(back == voxels);
    CHECK(chunk.solid_count() == static_cast<u32>(std::ranges::count_if(
                                     voxels, [](VoxelId id) { return id != empty_voxel; })));
}

TEST_CASE("voxel coordinates round down into chunks") {
    CHECK(chunk_of({0, 31, 32}) == ivec3(0, 0, 1));
    CHECK(chunk_of({-1, -32, -33}) == ivec3(-1, -1, -2));
    CHECK(local_of({-1, -32, -33}) == ivec3(31, 0, 31));
    CHECK(local_of({33, 64, 5}) == ivec3(1, 0, 5));
    CHECK(chunk_origin({-1, 2, 0}) == ivec3(-32, 64, 0));
}

TEST_CASE("volumes make chunks on demand and mark edits dirty") {
    VoxelVolume volume(0.5);
    CHECK(volume.get({100, -100, 3}) == empty_voxel);
    CHECK(!volume.set({100, -100, 3}, empty_voxel)); // nothing to make
    CHECK(volume.chunk_count() == 0);

    CHECK(volume.set({5, 5, 5}, 1));
    CHECK(volume.chunk_count() == 1);
    CHECK(volume.get({5, 5, 5}) == 1);
    auto dirty = volume.take_dirty();
    CHECK(dirty == std::vector<ivec3>{ivec3(0)});
    CHECK(volume.take_dirty().empty());

    // On a corner of its chunk: the three face neighbours there are dirty too.
    const u64 before = volume.find(ivec3(0))->revision;
    volume.set({0, 31, 0}, 2);
    CHECK(volume.find(ivec3(0))->revision > before);
    dirty = volume.take_dirty();
    std::ranges::sort(
        dirty, [](ivec3 a, ivec3 b) { return std::tie(a.x, a.y, a.z) < std::tie(b.x, b.y, b.z); });
    CHECK(dirty == std::vector<ivec3>{ivec3(-1, 0, 0), ivec3(0, 0, -1), ivec3(0), ivec3(0, 1, 0)});

    CHECK(volume.solid_count() == 2);
    volume.set({5, 5, 5}, empty_voxel);
    volume.set({0, 31, 0}, empty_voxel);
    CHECK(volume.chunk_count() == 1); // an empty chunk stays until pruned
    CHECK(volume.prune() == 1);
    CHECK(volume.chunk_count() == 0);
}

TEST_CASE("spheres fill and carve about as many voxels as their volume") {
    VoxelVolume volume;
    const f64 radius = 10.0;
    const u32 filled = volume.fill_sphere({0.0, 0.0, 0.0}, radius, 2);
    const f64 expected = 4.0 / 3.0 * std::numbers::pi * radius * radius * radius;
    CHECK(static_cast<f64>(filled) == doctest::Approx(expected).epsilon(0.03));
    CHECK(volume.chunk_count() == 8); // centred on a chunk corner
    CHECK(volume.solid_count() == filled);

    const u32 carved = volume.fill_sphere({0.0, 0.0, 10.0}, 4.0, empty_voxel);
    CHECK(carved > 0);
    CHECK(volume.solid_count() == filled - carved);
    CHECK(volume.fill_box({-2, -2, -2}, {1, 1, 1}, 3) == 64);
    CHECK(volume.get({-2, 1, 0}) == 3);
}

TEST_CASE("rays stop at the first solid voxel, through the face they enter") {
    VoxelVolume volume;
    volume.set({5, 0, 0}, 1);
    volume.set({-40, 3, -2}, 2); // two chunks away, in negative coordinates

    auto hit = volume.raycast({0.5, 0.5, 0.5}, {1.0, 0.0, 0.0}, 100.0);
    REQUIRE(hit);
    CHECK(hit->voxel == ivec3(5, 0, 0));
    CHECK(hit->normal == ivec3(-1, 0, 0));
    CHECK(hit->distance == doctest::Approx(4.5));
    CHECK(hit->id == 1);

    CHECK(!volume.raycast({0.5, 0.5, 0.5}, {1.0, 0.0, 0.0}, 4.0)); // too short
    CHECK(!volume.raycast({0.5, 0.5, 0.5}, {-1.0, 0.0, 0.0}, 100.0));
    CHECK(!volume.raycast({0.5, 0.5, 0.5}, {0.0, 0.0, 0.0}, 100.0));

    // Diagonal, across chunk borders, toward negative coordinates; length is ignored.
    const dvec3 target = dvec3(-40, 3, -2) + 0.5;
    const dvec3 from(0.25, 0.75, 0.5);
    hit = volume.raycast(from, (target - from) * 3.0, 100.0);
    REQUIRE(hit);
    CHECK(hit->voxel == ivec3(-40, 3, -2));
    CHECK(hit->distance < glm::distance(from, target));
    CHECK(hit->distance > glm::distance(from, target) - 1.0);
    CHECK(hit->normal == ivec3(1, 0, 0)); // mostly travelling -x: enters the +x face

    // Starting inside a solid voxel.
    hit = volume.raycast({5.5, 0.5, 0.5}, {0.0, 1.0, 0.0}, 10.0);
    REQUIRE(hit);
    CHECK(hit->distance == 0.0);
    CHECK(hit->normal == ivec3(0));
}

TEST_CASE("one voxel meshes to a closed cube of six quads") {
    VoxelVolume volume(0.5);
    volume.set({3, 4, 5}, 2);
    const geometry::MeshData mesh = mesh_chunk(volume, ivec3(0));
    CHECK(mesh.vertices.size() == 24);
    CHECK(mesh.triangle_count() == 12);
    CHECK(geometry::is_closed(mesh));
    CHECK(geometry::signed_volume(mesh) == doctest::Approx(0.125)); // counter-clockwise
    const geometry::Bounds box = geometry::bounds(mesh);
    CHECK(box.min == vec3(1.5F, 2.0F, 2.5F));
    CHECK(box.max == vec3(2.0F, 2.5F, 3.0F));
    for (const auto& vertex : mesh.vertices) {
        CHECK(vertex.color == palette_colors[2]);
        CHECK(glm::length(vertex.normal) == doctest::Approx(1.0F));
    }
}

TEST_CASE("greedy meshing merges equal faces, and only equal ones") {
    VoxelVolume volume;
    volume.fill_box({0, 0, 0}, {31, 31, 31}, 1); // the whole chunk, alone
    geometry::MeshData mesh = mesh_chunk(volume, ivec3(0));
    CHECK(mesh.triangle_count() == 12); // flat faces: 2 triangles each, not 2048
    CHECK(mesh_chunk(volume, ivec3(0), false).triangle_count() == 6 * 32 * 32 * 2);
    CHECK(geometry::signed_volume(mesh) == doctest::Approx(32.0 * 32.0 * 32.0));

    volume.clear();
    volume.set({0, 0, 0}, 1);
    volume.set({1, 0, 0}, 1);
    CHECK(mesh_chunk(volume, ivec3(0)).triangle_count() == 12); // a 2 x 1 x 1 box
    volume.set({1, 0, 0}, 2);
    CHECK(mesh_chunk(volume, ivec3(0)).triangle_count() == 20); // two colours: 10 quads

    // A 3D checkerboard has nothing to merge.
    volume.clear();
    for (i32 z = 0; z < 8; ++z) {
        for (i32 y = 0; y < 8; ++y) {
            for (i32 x = 0; x < 8; ++x) {
                if ((x + y + z) % 2 == 0) {
                    volume.set({x, y, z}, 3);
                }
            }
        }
    }
    CHECK(mesh_chunk(volume, ivec3(0)).triangle_count() ==
          mesh_chunk(volume, ivec3(0), false).triangle_count());
}

TEST_CASE("greedy and naive meshes enclose the same volume: the voxels'") {
    VoxelVolume volume(0.25);
    Pcg32 random(17);
    volume.fill_sphere({16.0, 16.0, 16.0}, 13.0, 1);
    // One type, but curved: each slice's faces are a thin stepped ring, the worst case
    // for merging. Still half the triangles.
    CHECK(mesh_chunk(volume, ivec3(0)).triangle_count() * 2 <
          mesh_chunk(volume, ivec3(0), false).triangle_count());
    for (int i = 0; i < 40; ++i) { // lumps and holes of other types
        const dvec3 at(random.uniform(4.0, 28.0), random.uniform(4.0, 28.0),
                       random.uniform(4.0, 28.0));
        volume.fill_sphere(at, random.uniform(1.0, 4.0), static_cast<VoxelId>(random.below(4)));
    }
    const geometry::MeshData greedy = mesh_chunk(volume, ivec3(0));
    const geometry::MeshData naive = mesh_chunk(volume, ivec3(0), false);
    const f64 voxels = static_cast<f64>(volume.solid_count()) * 0.25 * 0.25 * 0.25;
    CHECK(geometry::signed_volume(naive) == doctest::Approx(voxels));
    CHECK(geometry::signed_volume(greedy) == doctest::Approx(voxels));
    CHECK(greedy.triangle_count() < naive.triangle_count());
}

TEST_CASE("faces against solid neighbouring chunks are hidden") {
    VoxelVolume volume;
    volume.fill_box({0, 0, 0}, {63, 31, 31}, 1); // two chunks side by side
    const geometry::MeshData left = mesh_chunk(volume, ivec3(0));
    CHECK(left.triangle_count() == 10); // the face against chunk (1, 0, 0) is gone
    for (const auto& vertex : left.vertices) {
        CHECK(vertex.normal != vec3(1, 0, 0));
    }
    // A sphere over eight chunks, around negative coordinates: the chunks' meshes
    // together enclose exactly its voxels.
    volume.clear();
    volume.fill_sphere({0.0, 0.0, 0.0}, 20.0, 2);
    CHECK(meshed_volume(volume) == doctest::Approx(static_cast<f64>(volume.solid_count())));
}

TEST_CASE("the meshing queue meshes on worker threads; tickets order the results") {
    JobSystem jobs({.worker_threads = 3});
    VoxelVolume volume(0.5);
    volume.fill_sphere({0.0, 0.0, 0.0}, 40.0, 1);
    const auto colors = std::make_shared<const std::vector<vec3>>(palette_colors);
    MeshingQueue queue(&jobs);
    std::map<std::tuple<i32, i32, i32>, u64> tickets;
    u64 last = 0;
    for (const ivec3 chunk : volume.take_dirty()) {
        const u64 ticket = queue.submit(7, volume, chunk, colors);
        CHECK(ticket > last);
        last = ticket;
        tickets[{chunk.x, chunk.y, chunk.z}] = ticket;
    }
    CHECK(queue.pending() == tickets.size());
    queue.wait();
    const std::vector<ChunkMesh> done = queue.collect();
    CHECK(done.size() == tickets.size());
    CHECK(queue.pending() == 0);
    usize triangles = 0;
    for (const ChunkMesh& mesh : done) {
        CHECK(mesh.owner == 7);
        CHECK(mesh.ticket == tickets.at({mesh.chunk.x, mesh.chunk.y, mesh.chunk.z}));
        CHECK(mesh.mesh.triangle_count() == mesh_chunk(volume, mesh.chunk).triangle_count());
        triangles += mesh.mesh.triangle_count();
    }
    CHECK(triangles > 0);

    // Without a job system it meshes at once.
    MeshingQueue inline_queue(nullptr);
    inline_queue.submit(1, volume, ivec3(0), colors);
    CHECK(inline_queue.collect().size() == 1);
}

TEST_CASE("voxel body definitions refuse what they cannot make") {
    CHECK(small_body().validate());
    VoxelBodyDef def = small_body();
    def.types.clear();
    CHECK(!def.validate());
    def = small_body();
    def.surface = "cheese";
    CHECK(!def.validate());
    def = small_body();
    def.types.push_back({.name = "rock", .color = vec3(1.0F), .strength = 1e5}); // a second
    CHECK(!def.validate());
    def = small_body();
    def.types.front().strength = 0.0;
    CHECK(!def.validate());
    def = small_body();
    def.voxel_size = 0.001; // 25 000 voxels across
    CHECK(!def.validate());
    def = small_body();
    def.vein = "";
    CHECK(def.validate()); // veins are optional
    CHECK(small_body().id_of("rock") == 2);
    CHECK(small_body().id_of("nothing") == empty_voxel);
    CHECK(small_body().colors().size() == 4);
}

TEST_CASE("generated bodies: a rough sphere with a crust, a core and veins") {
    const VoxelBodyDef def = small_body();
    auto volume = generate_volume(def, nullptr);
    REQUIRE(volume);
    CHECK(volume->voxel_size() == 0.5);
    const f64 cube = std::pow(def.radius / def.voxel_size, 3.0);
    const f64 solid = static_cast<f64>(volume->solid_count());
    CHECK(solid > 4.0 / 3.0 * std::numbers::pi * cube * std::pow(1.0 - def.roughness, 3.0));
    CHECK(solid < 4.0 / 3.0 * std::numbers::pi * cube * std::pow(1.0 + def.roughness, 3.0));

    std::map<VoxelId, u64> by_type;
    f64 farthest = 0.0;
    for (const auto& [chunk, entry] : volume->chunks()) {
        for (i32 z = 0; z < chunk_size; ++z) {
            for (i32 y = 0; y < chunk_size; ++y) {
                for (i32 x = 0; x < chunk_size; ++x) {
                    const VoxelId id = entry.chunk.get({x, y, z});
                    if (id == empty_voxel) {
                        continue;
                    }
                    ++by_type[id];
                    const dvec3 p = (dvec3(chunk_origin(chunk) + ivec3(x, y, z)) + 0.5) * 0.5;
                    farthest = std::max(farthest, glm::length(p));
                }
            }
        }
    }
    CHECK(farthest <= def.radius * (1.0 + def.roughness));
    CHECK(by_type.size() == 3);
    CHECK(by_type[def.id_of("rock")] > by_type[def.id_of("ice")]);
    CHECK(by_type[def.id_of("ice")] > 0);
    CHECK(by_type[def.id_of("regolith")] > 0);

    // On one machine: the same every time, in parallel or not.
    JobSystem jobs({.worker_threads = 3});
    auto again = generate_volume(def, &jobs);
    REQUIRE(again);
    CHECK(again->solid_count() == volume->solid_count());
    CHECK(again->chunk_count() == volume->chunk_count());
    // Another seed, another shape.
    VoxelBodyDef other = def;
    other.seed = 43;
    CHECK(generate_volume(other, nullptr)->solid_count() != volume->solid_count());

    CHECK(!generate_volume(VoxelBodyDef{}, nullptr)); // no types: refused
}

TEST_CASE("voxel bodies are data: read from JSON, written back") {
    reflect::TypeRegistry types;
    REQUIRE(register_types(types));
    const std::string text = R"({
        "$type": "plato.VoxelBody@1",
        "voxel_size": 0.5,
        "radius": 6,
        "types": [ { "name": "rock", "color": [0.3, 0.3, 0.3] },
                   { "name": "dust", "color": [0.5, 0.45, 0.4] } ],
        "surface": "dust",
        "interior": "rock"
    })";
    const auto def = reflect::from_json<VoxelBodyDef>(types, text);
    REQUIRE(def);
    CHECK(def->types.size() == 2);
    CHECK(def->types[1].name == "dust");
    CHECK(def->vein.empty());
    CHECK(def->octaves == VoxelBodyDef{}.octaves); // defaults kept
    const auto written = reflect::to_json(types, *def);
    REQUIRE(written);
    const auto back = reflect::from_json<VoxelBodyDef>(types, *written);
    REQUIRE(back);
    CHECK(back->types[0].color == def->types[0].color);

    // A definition validate() refuses does not load.
    CHECK(!reflect::from_json<VoxelBodyDef>(
        types, R"({"$type": "plato.VoxelBody@1", "types": [], "surface": "x"})"));
}
