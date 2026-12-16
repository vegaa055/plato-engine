// Procedural geometry: primitives, asteroids, shapes as data, and the noise behind them.
#include <plato/core/noise.hpp>
#include <plato/core/random.hpp>
#include <plato/geometry/asteroid.hpp>
#include <plato/geometry/primitives.hpp>
#include <plato/geometry/shape.hpp>
#include <plato/reflect/registry.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

using namespace plato;
using namespace plato::geometry;

namespace {

/// Every index in range, every normal unit length, every triangle counter-clockwise
/// from outside (its geometric normal points away from the centre), and the whole
/// thing closed with a positive volume.
void check_solid(const MeshData& mesh) {
    REQUIRE(!mesh.indices.empty());
    REQUIRE(mesh.indices.size() % 3 == 0);
    CHECK(std::ranges::all_of(mesh.indices, [&](u32 i) { return i < mesh.vertices.size(); }));
    for (const Vertex& v : mesh.vertices) {
        CHECK(glm::length(v.normal) == doctest::Approx(1.0F).epsilon(1e-4));
    }
    CHECK(is_closed(mesh));
    CHECK(signed_volume(mesh) > 0.0);
}

/// For convex shapes centred on the origin: every face points away from the centre.
void check_outward(const MeshData& mesh) {
    int inward = 0;
    for (usize t = 0; t < mesh.indices.size(); t += 3) {
        const vec3& a = mesh.vertices[mesh.indices[t]].position;
        const vec3& b = mesh.vertices[mesh.indices[t + 1]].position;
        const vec3& c = mesh.vertices[mesh.indices[t + 2]].position;
        const vec3 face = glm::cross(b - a, c - a);
        if (glm::dot(face, (a + b + c) / 3.0F) <= 0.0F) {
            ++inward;
        }
    }
    CHECK(inward == 0);
}

void check_flat(const MeshData& mesh) {
    REQUIRE(mesh.vertices.size() == mesh.indices.size());
    for (usize t = 0; t < mesh.indices.size(); t += 3) {
        const Vertex& a = mesh.vertices[mesh.indices[t]];
        const Vertex& b = mesh.vertices[mesh.indices[t + 1]];
        const Vertex& c = mesh.vertices[mesh.indices[t + 2]];
        const vec3 face =
            glm::normalize(glm::cross(b.position - a.position, c.position - a.position));
        CHECK(glm::dot(face, a.normal) == doctest::Approx(1.0F).epsilon(1e-4));
        CHECK(a.normal == b.normal);
        CHECK(a.normal == c.normal);
        CHECK(a.color == b.color);
        CHECK(a.color == c.color);
    }
}

f64 relative_error(f64 actual, f64 expected) {
    return std::abs(actual - expected) / expected;
}

} // namespace

TEST_CASE("random numbers are deterministic and in range") {
    Pcg32 a(42);
    Pcg32 b(42);
    Pcg32 c(43);
    bool differs = false;
    for (int i = 0; i < 100; ++i) {
        const u32 x = a.next();
        CHECK(x == b.next());
        differs = differs || x != c.next();
    }
    CHECK(differs);
    // The reference sequence: PCG32's demo output for seed 42, stream 54.
    Pcg32 reference(42, 54);
    CHECK(reference.next() == 0xa15c02b7U);
    CHECK(reference.next() == 0x7b47f409U);
    CHECK(reference.next() == 0xba1d3330U);

    f64 sum = 0.0;
    for (int i = 0; i < 10000; ++i) {
        const f64 u = a.uniform();
        REQUIRE(u >= 0.0);
        REQUIRE(u < 1.0);
        sum += u;
        REQUIRE(a.below(7) < 7U);
        CHECK(glm::length(a.unit_vector()) == doctest::Approx(1.0));
    }
    CHECK(sum / 10000.0 == doctest::Approx(0.5).epsilon(0.02));
}

TEST_CASE("noise is smooth, bounded, seeded, and zero on the lattice") {
    const dvec3 lattice(3.0, -2.0, 5.0);
    CHECK(noise::gradient(lattice, 1) == 0.0);
    f64 low = 0.0;
    f64 high = 0.0;
    f64 max_step = 0.0;
    f64 previous = noise::gradient(dvec3(0.0, 0.37, 0.71), 9);
    for (int i = 1; i < 20000; ++i) {
        const dvec3 p(static_cast<f64>(i) * 0.001, 0.37, 0.71);
        const f64 n = noise::gradient(p, 9);
        low = std::min(low, n);
        high = std::max(high, n);
        max_step = std::max(max_step, std::abs(n - previous));
        previous = n;
    }
    CHECK(low > -1.1);
    CHECK(high < 1.1);
    CHECK(high - low > 0.5); // it does vary
    CHECK(max_step < 0.01);  // continuous: small steps make small changes
    const dvec3 p(0.3, 1.7, -2.2);
    CHECK(noise::gradient(p, 5) == noise::gradient(p, 5));
    CHECK(noise::gradient(p, 5) != noise::gradient(p, 6));
    const f64 f = noise::fbm(p, {.octaves = 6}, 5);
    CHECK(std::abs(f) < 1.0);
    CHECK(f == noise::fbm(p, {.octaves = 6}, 5));
}

TEST_CASE("boxes: 24 flat vertices, size as full extents") {
    const vec3 size(2.0F, 4.0F, 1.0F);
    const MeshData box = make_box(size, vec3(0.5F));
    CHECK(box.vertices.size() == 24);
    CHECK(box.indices.size() == 36);
    check_solid(box);
    check_outward(box);
    for (const Vertex& v : box.vertices) {
        CHECK(glm::abs(v.position) == size * 0.5F);
        CHECK(glm::dot(v.position, v.normal) > 0.0F); // on the face its normal names
        CHECK(v.color == vec3(0.5F));
    }
    for (usize t = 0; t < box.indices.size(); t += 3) {
        const Vertex& a = box.vertices[box.indices[t]];
        const vec3 face =
            glm::normalize(glm::cross(box.vertices[box.indices[t + 1]].position - a.position,
                                      box.vertices[box.indices[t + 2]].position - a.position));
        CHECK(glm::dot(face, a.normal) == doctest::Approx(1.0F));
    }
    CHECK(signed_volume(box) == doctest::Approx(8.0));
    const Bounds b = bounds(box);
    CHECK(b.min == -size * 0.5F);
    CHECK(b.max == size * 0.5F);
}

TEST_CASE("boxes take a colour per face") {
    const vec3 colors[6] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 0}, {0, 1, 1}, {1, 0, 1}};
    const MeshData box = make_box(vec3(1.0F), colors);
    // +x, -x, +y, -y, +z, -z, four vertices each.
    for (usize f = 0; f < 6; ++f) {
        CHECK(box.vertices[f * 4].color == colors[f]);
    }
    CHECK(box.vertices[0].normal == vec3(1, 0, 0));
    CHECK(box.vertices[20].normal == vec3(0, 0, -1));
}

TEST_CASE("UV spheres: closed, outward, close to the true volume") {
    for (const Shading shading : {Shading::Smooth, Shading::Flat}) {
        const MeshData sphere = make_uv_sphere(vec3(2.0F), 32, 16, vec3(1.0F), shading);
        check_solid(sphere);
        check_outward(sphere);
        CHECK(sphere.triangle_count() == 2 * 32 + 32 * 2 * 14);
        CHECK(relative_error(signed_volume(sphere), 4.0 / 3.0 * std::numbers::pi) < 0.03);
        if (shading == Shading::Smooth) {
            CHECK(sphere.vertices.size() == 2 + 32 * 15);
            for (const Vertex& v : sphere.vertices) {
                CHECK(glm::length(v.position) == doctest::Approx(1.0F));
                CHECK(glm::dot(v.normal, glm::normalize(v.position)) == doctest::Approx(1.0F));
            }
        } else {
            check_flat(sphere);
        }
    }
    // The smallest one allowed is still a solid.
    const MeshData tiny = make_uv_sphere(vec3(1.0F), 0, 0, vec3(1.0F), Shading::Smooth);
    check_solid(tiny);
    CHECK(tiny.triangle_count() == 6);
}

TEST_CASE("icospheres: 20 * 4^n even triangles on the sphere") {
    for (u32 n = 0; n <= 4; ++n) {
        const MeshData sphere = make_icosphere(vec3(2.0F), n, vec3(1.0F), Shading::Smooth);
        CAPTURE(n);
        CHECK(sphere.triangle_count() == 20U << (2 * n));
        CHECK(sphere.vertices.size() == 10 * (1U << (2 * n)) + 2); // Euler: V = F/2 + 2
        check_solid(sphere);
        check_outward(sphere);
        for (const Vertex& v : sphere.vertices) {
            CHECK(glm::length(v.position) == doctest::Approx(1.0F));
        }
    }
    const MeshData fine = make_icosphere(vec3(2.0F), 4, vec3(1.0F), Shading::Flat);
    check_flat(fine);
    CHECK(relative_error(signed_volume(fine), 4.0 / 3.0 * std::numbers::pi) < 0.01);
    // Too many subdivisions clamp rather than run out of memory.
    CHECK(make_icosphere(vec3(1.0F), 99, vec3(1.0F), Shading::Smooth).triangle_count() ==
          20U << (2 * max_icosphere_subdivisions));
}

TEST_CASE("ellipsoids keep true normals") {
    const vec3 size(4.0F, 1.0F, 2.0F);
    const MeshData egg = make_icosphere(size, 3, vec3(1.0F), Shading::Smooth);
    check_solid(egg);
    const vec3 half = size * 0.5F;
    for (const Vertex& v : egg.vertices) {
        const vec3 q = v.position / half;
        CHECK(glm::dot(q, q) == doctest::Approx(1.0F).epsilon(1e-4));
        const vec3 expected = glm::normalize(v.position / (half * half)); // the gradient
        CHECK(glm::dot(v.normal, expected) == doctest::Approx(1.0F).epsilon(1e-4));
    }
    CHECK(relative_error(signed_volume(egg), 4.0 / 3.0 * std::numbers::pi * 2.0 * 0.5 * 1.0) <
          0.02);
}

TEST_CASE("cylinders: sharp caps, round sides") {
    const MeshData smooth = make_cylinder(vec3(2.0F, 3.0F, 2.0F), 48, vec3(1.0F), Shading::Smooth);
    check_solid(smooth);
    check_outward(smooth);
    CHECK(smooth.triangle_count() == 48 * 4);
    CHECK(relative_error(signed_volume(smooth), std::numbers::pi * 3.0) < 0.01);
    for (const Vertex& v : smooth.vertices) {
        if (v.normal.y == 0.0F) { // on the side: horizontal, straight out
            CHECK(glm::dot(v.normal, glm::normalize(vec3(v.position.x, 0, v.position.z))) ==
                  doctest::Approx(1.0F));
        } else { // on a cap: straight up or down
            CHECK(std::abs(v.normal.y) == 1.0F);
            CHECK(v.normal.y * v.position.y > 0.0F);
        }
    }
    const MeshData flat = make_cylinder(vec3(1.0F), 6, vec3(1.0F), Shading::Flat);
    check_solid(flat);
    check_flat(flat);
    const Bounds b = bounds(flat);
    CHECK(b.max.y == 0.5F);
    CHECK(b.min.y == -0.5F);
    CHECK(b.max.x == 0.5F);
}

TEST_CASE("flatten keeps the surface and drops degenerate triangles") {
    MeshData mesh = make_icosphere(vec3(1.0F), 1, vec3(0.2F, 0.4F, 0.6F), Shading::Smooth);
    const f64 volume = signed_volume(mesh);
    const usize triangles = mesh.triangle_count();
    mesh.indices.insert(mesh.indices.end(), {0U, 0U, 1U}); // degenerate
    flatten(mesh);
    CHECK(mesh.triangle_count() == triangles);
    CHECK(signed_volume(mesh) == doctest::Approx(volume));
    check_flat(mesh);
    CHECK(mesh.vertices.front().color == vec3(0.2F, 0.4F, 0.6F));
}

TEST_CASE("asteroids: closed, lumpy, deterministic, different per seed") {
    const vec3 size(2.0F, 1.6F, 1.8F);
    const AsteroidParams params{.seed = 7, .craters = 12};
    REQUIRE(params.validate());
    const MeshData rock = make_asteroid(size, 3, params, vec3(0.5F), Shading::Smooth);
    check_solid(rock);
    CHECK(rock.triangle_count() == 1280);

    // Lumpy: the radius (in the ellipsoid's own units) varies, but not wildly.
    f64 low = 10.0;
    f64 high = 0.0;
    for (const Vertex& v : rock.vertices) {
        const f64 r = glm::length(dvec3(v.position) / (dvec3(size) * 0.5));
        low = std::min(low, r);
        high = std::max(high, r);
    }
    CHECK(low >= 0.2 - 1e-6);
    CHECK(high - low > 0.1);
    CHECK(high < 1.5);

    // The same parameters give the same rock, to the bit.
    const MeshData again = make_asteroid(size, 3, params, vec3(0.5F), Shading::Smooth);
    REQUIRE(again.vertices.size() == rock.vertices.size());
    bool same = true;
    for (usize i = 0; i < rock.vertices.size(); ++i) {
        same = same && rock.vertices[i].position == again.vertices[i].position &&
               rock.vertices[i].color == again.vertices[i].color;
    }
    CHECK(same);
    // Another seed, another rock.
    const MeshData other =
        make_asteroid(size, 3, {.seed = 8, .craters = 12}, vec3(0.5F), Shading::Smooth);
    usize moved = 0;
    for (usize i = 0; i < rock.vertices.size(); ++i) {
        moved += rock.vertices[i].position != other.vertices[i].position ? 1U : 0U;
    }
    CHECK(moved > rock.vertices.size() / 2);

    const MeshData flat = make_asteroid(size, 2, params, vec3(0.5F), Shading::Flat);
    check_solid(flat);
    check_flat(flat);
    // A smooth sphere with no roughness or craters is just the ellipsoid.
    const MeshData plain = make_asteroid(vec3(2.0F), 2, {.roughness = 0.0F, .craters = 0},
                                         vec3(1.0F), Shading::Smooth);
    for (const Vertex& v : plain.vertices) {
        CHECK(glm::length(v.position) == doctest::Approx(1.0F));
    }
}

TEST_CASE("asteroid parameters are checked") {
    CHECK(AsteroidParams{}.validate());
    CHECK(!AsteroidParams{.roughness = 2.0F}.validate());
    CHECK(!AsteroidParams{.frequency = 0.0F}.validate());
    CHECK(!AsteroidParams{.octaves = 0}.validate());
    CHECK(!AsteroidParams{.craters = 1000}.validate());
    CHECK(!AsteroidParams{.crater_depth = 0.9F}.validate());
    CHECK(!AsteroidParams{.color_variation = -0.1F}.validate());
}

TEST_CASE("shapes generate every kind, and refuse bad definitions") {
    for (const char* kind : {"box", "uv_sphere", "icosphere", "cylinder", "asteroid"}) {
        CAPTURE(kind);
        const ShapeDef shape{.kind = kind, .size = vec3(1.0F, 2.0F, 1.5F), .detail = 6};
        const auto mesh = generate(shape);
        REQUIRE(mesh);
        check_solid(*mesh);
    }
    CHECK(!generate({.kind = "teapot"}));
    CHECK(!generate({.kind = "box", .size = vec3(1.0F, 0.0F, 1.0F)}));
    CHECK(!generate({.kind = "cylinder", .detail = 2}));
    CHECK(!generate({.kind = "icosphere", .detail = 8}));
    CHECK(!generate({.kind = "icosphere", .face_colors = {vec3(1.0F)}}));
    CHECK(!generate({.kind = "asteroid", .asteroid = {.octaves = 40}}));

    const ShapeDef coloured{
        .kind = "box",
        .face_colors = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 0}, {0, 1, 1}, {1, 0, 1}}};
    const auto box = generate(coloured);
    REQUIRE(box);
    CHECK(box->vertices[8].color == vec3(0, 0, 1)); // +y
    // Smooth or flat by the flag.
    const auto smooth = generate({.kind = "icosphere", .detail = 1, .flat = false});
    const auto flat = generate({.kind = "icosphere", .detail = 1, .flat = true});
    REQUIRE(smooth);
    REQUIRE(flat);
    CHECK(smooth->vertices.size() == 42);
    CHECK(flat->vertices.size() == 240);
}

TEST_CASE("shapes are data: read from JSON, written back") {
    reflect::TypeRegistry types;
    REQUIRE(register_types(types));
    const std::string text = R"({
        "$type": "plato.Shape@1",
        "kind": "asteroid",
        "size": [1, 0.8, 0.9],
        "detail": 2,
        "color": [0.42, 0.39, 0.36],
        "asteroid": { "seed": 7, "craters": 14 }
    })";
    const auto shape = reflect::from_json<ShapeDef>(types, text);
    REQUIRE(shape);
    CHECK(shape->kind == "asteroid");
    CHECK(shape->asteroid.seed == 7);
    CHECK(shape->asteroid.craters == 14);
    CHECK(shape->asteroid.roughness == AsteroidParams{}.roughness); // defaults kept
    CHECK(shape->flat);
    const auto written = reflect::to_json(types, *shape);
    REQUIRE(written);
    const auto back = reflect::from_json<ShapeDef>(types, *written);
    REQUIRE(back);
    CHECK(back->size == shape->size);
    CHECK(generate(*back)->vertices.size() == generate(*shape)->vertices.size());

    // A definition validate() refuses does not load.
    CHECK(!reflect::from_json<ShapeDef>(types, R"({"$type": "plato.Shape@1", "kind": "teapot"})"));
}
