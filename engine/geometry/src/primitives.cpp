#include <plato/geometry/primitives.hpp>

#include <algorithm>
#include <map>
#include <numbers>

namespace plato::geometry {

namespace {

constexpr f64 tau = 2.0 * std::numbers::pi;

/// The outward normal of the ellipsoid with these half extents, at `p` on it.
vec3 ellipsoid_normal(const dvec3& p, const dvec3& half) {
    return vec3(glm::normalize(p / (half * half)));
}

void finish(MeshData& mesh, Shading shading) {
    if (shading == Shading::Flat) {
        flatten(mesh);
    }
}

} // namespace

MeshData make_box(vec3 size, const vec3 (&face_colors)[6]) {
    struct Face {
        vec3 normal;
        vec3 u; ///< Along the face, so that u x v = normal (counter-clockwise from outside).
        vec3 v;
    };
    const Face faces[6] = {
        {.normal = {1, 0, 0}, .u = {0, 0, -1}, .v = {0, 1, 0}},
        {.normal = {-1, 0, 0}, .u = {0, 0, 1}, .v = {0, 1, 0}},
        {.normal = {0, 1, 0}, .u = {1, 0, 0}, .v = {0, 0, -1}},
        {.normal = {0, -1, 0}, .u = {1, 0, 0}, .v = {0, 0, 1}},
        {.normal = {0, 0, 1}, .u = {1, 0, 0}, .v = {0, 1, 0}},
        {.normal = {0, 0, -1}, .u = {-1, 0, 0}, .v = {0, 1, 0}},
    };
    const vec3 half = size * 0.5F;
    MeshData mesh;
    mesh.vertices.reserve(24);
    mesh.indices.reserve(36);
    for (usize f = 0; f < 6; ++f) {
        const Face& face = faces[f];
        const auto base = static_cast<u32>(mesh.vertices.size());
        const vec2 corners[4] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        for (const vec2& c : corners) {
            const vec3 unit = face.normal + face.u * c.x + face.v * c.y;
            mesh.vertices.push_back(
                {.position = unit * half, .normal = face.normal, .color = face_colors[f]});
        }
        for (const u32 i : {0U, 1U, 2U, 0U, 2U, 3U}) {
            mesh.indices.push_back(base + i);
        }
    }
    return mesh;
}

MeshData make_box(vec3 size, vec3 color) {
    const vec3 colors[6] = {color, color, color, color, color, color};
    return make_box(size, colors);
}

MeshData make_uv_sphere(vec3 size, u32 segments, u32 rings, vec3 color, Shading shading) {
    segments = std::max(segments, 3U);
    rings = std::max(rings, 2U);
    const dvec3 half = dvec3(size) * 0.5;
    MeshData mesh;
    const auto add = [&](const dvec3& unit) {
        const dvec3 p = unit * half;
        mesh.vertices.push_back(
            {.position = vec3(p), .normal = ellipsoid_normal(p, half), .color = color});
    };
    add({0.0, 1.0, 0.0}); // north pole: 0
    for (u32 r = 1; r < rings; ++r) {
        const f64 theta = std::numbers::pi * static_cast<f64>(r) / static_cast<f64>(rings);
        for (u32 j = 0; j < segments; ++j) {
            const f64 phi = tau * static_cast<f64>(j) / static_cast<f64>(segments);
            add({std::sin(theta) * std::cos(phi), std::cos(theta),
                 std::sin(theta) * std::sin(phi)});
        }
    }
    add({0.0, -1.0, 0.0}); // south pole
    const auto south = static_cast<u32>(mesh.vertices.size() - 1);
    const auto at = [segments](u32 ring, u32 j) { return 1 + ring * segments + j % segments; };

    // Longitude grows toward +z: seen from outside, that is leftward, which sets the
    // order of each triangle below (counter-clockwise from outside).
    for (u32 j = 0; j < segments; ++j) {
        mesh.indices.insert(mesh.indices.end(), {0U, at(0, j + 1), at(0, j)});
    }
    for (u32 r = 0; r + 2 < rings; ++r) {
        for (u32 j = 0; j < segments; ++j) {
            const u32 upper = at(r, j);
            const u32 upper_next = at(r, j + 1);
            const u32 lower = at(r + 1, j);
            const u32 lower_next = at(r + 1, j + 1);
            mesh.indices.insert(mesh.indices.end(),
                                {lower, upper, upper_next, lower, upper_next, lower_next});
        }
    }
    for (u32 j = 0; j < segments; ++j) {
        mesh.indices.insert(mesh.indices.end(), {south, at(rings - 2, j), at(rings - 2, j + 1)});
    }
    finish(mesh, shading);
    return mesh;
}

MeshData make_icosphere(vec3 size, u32 subdivisions, vec3 color, Shading shading) {
    subdivisions = std::min(subdivisions, max_icosphere_subdivisions);
    const f64 t = (1.0 + std::sqrt(5.0)) / 2.0;
    std::vector<dvec3> points = {{-1, t, 0}, {1, t, 0}, {-1, -t, 0}, {1, -t, 0},
                                 {0, -1, t}, {0, 1, t}, {0, -1, -t}, {0, 1, -t},
                                 {t, 0, -1}, {t, 0, 1}, {-t, 0, -1}, {-t, 0, 1}};
    for (dvec3& p : points) {
        p = glm::normalize(p);
    }
    std::vector<u32> triangles = {0, 11, 5, 0, 5,  1,  0,  1,  7,  0,  7, 10, 0, 10, 11,
                                  1, 5,  9, 5, 11, 4,  11, 10, 2,  10, 7, 6,  7, 1,  8,
                                  3, 9,  4, 3, 4,  2,  3,  2,  6,  3,  6, 8,  3, 8,  9,
                                  4, 9,  5, 2, 4,  11, 6,  2,  10, 8,  6, 7,  9, 8,  1};
    for (u32 level = 0; level < subdivisions; ++level) {
        std::map<std::pair<u32, u32>, u32> midpoints;
        const auto midpoint = [&](u32 a, u32 b) {
            const auto key = std::minmax(a, b);
            const auto [found, added] =
                midpoints.try_emplace({key.first, key.second}, static_cast<u32>(points.size()));
            if (added) {
                points.push_back(glm::normalize(points[a] + points[b]));
            }
            return found->second;
        };
        std::vector<u32> finer;
        finer.reserve(triangles.size() * 4);
        for (usize i = 0; i < triangles.size(); i += 3) {
            const u32 a = triangles[i];
            const u32 b = triangles[i + 1];
            const u32 c = triangles[i + 2];
            const u32 ab = midpoint(a, b);
            const u32 bc = midpoint(b, c);
            const u32 ca = midpoint(c, a);
            finer.insert(finer.end(), {a, ab, ca, b, bc, ab, c, ca, bc, ab, bc, ca});
        }
        triangles = std::move(finer);
    }
    const dvec3 half = dvec3(size) * 0.5;
    MeshData mesh;
    mesh.vertices.reserve(points.size());
    for (const dvec3& unit : points) {
        const dvec3 p = unit * half;
        mesh.vertices.push_back(
            {.position = vec3(p), .normal = ellipsoid_normal(p, half), .color = color});
    }
    mesh.indices = std::move(triangles);
    finish(mesh, shading);
    return mesh;
}

MeshData make_cylinder(vec3 size, u32 segments, vec3 color, Shading shading) {
    segments = std::max(segments, 3U);
    const dvec3 half = dvec3(size) * 0.5;
    MeshData mesh;
    const auto ring_point = [&](u32 j, f64 y) {
        const f64 phi = tau * static_cast<f64>(j % segments) / static_cast<f64>(segments);
        return dvec3(half.x * std::cos(phi), y, half.z * std::sin(phi));
    };
    const auto add = [&](const dvec3& p, const vec3& normal) {
        mesh.vertices.push_back({.position = vec3(p), .normal = normal, .color = color});
        return static_cast<u32>(mesh.vertices.size() - 1);
    };

    // The side: one ring at each end, normals out of the (elliptic) side.
    std::vector<u32> top(segments);
    std::vector<u32> bottom(segments);
    for (u32 j = 0; j < segments; ++j) {
        const dvec3 upper = ring_point(j, half.y);
        const vec3 normal(
            glm::normalize(dvec3(upper.x / (half.x * half.x), 0.0, upper.z / (half.z * half.z))));
        top[j] = add(upper, normal);
        bottom[j] = add(ring_point(j, -half.y), normal);
    }
    for (u32 j = 0; j < segments; ++j) {
        const u32 next = (j + 1) % segments;
        mesh.indices.insert(mesh.indices.end(),
                            {bottom[j], top[j], top[next], bottom[j], top[next], bottom[next]});
    }
    // The caps: their own vertices, so their edges stay sharp.
    const u32 top_centre = add({0.0, half.y, 0.0}, {0.0F, 1.0F, 0.0F});
    const u32 bottom_centre = add({0.0, -half.y, 0.0}, {0.0F, -1.0F, 0.0F});
    const u32 top_ring = static_cast<u32>(mesh.vertices.size());
    for (u32 j = 0; j < segments; ++j) {
        add(ring_point(j, half.y), {0.0F, 1.0F, 0.0F});
    }
    const u32 bottom_ring = static_cast<u32>(mesh.vertices.size());
    for (u32 j = 0; j < segments; ++j) {
        add(ring_point(j, -half.y), {0.0F, -1.0F, 0.0F});
    }
    for (u32 j = 0; j < segments; ++j) {
        const u32 next = (j + 1) % segments;
        mesh.indices.insert(mesh.indices.end(), {top_centre, top_ring + next, top_ring + j});
        mesh.indices.insert(mesh.indices.end(),
                            {bottom_centre, bottom_ring + j, bottom_ring + next});
    }
    finish(mesh, shading);
    return mesh;
}

} // namespace plato::geometry
