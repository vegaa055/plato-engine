#include <plato/render/mesh.hpp>

namespace plato::render {

MeshData make_box(vec3 half_extents, const vec3 (&face_colors)[6]) {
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
                {.position = unit * half_extents, .normal = face.normal, .color = face_colors[f]});
        }
        for (const u32 i : {0U, 1U, 2U, 0U, 2U, 3U}) {
            mesh.indices.push_back(base + i);
        }
    }
    return mesh;
}

MeshData make_box(vec3 half_extents, vec3 color) {
    const vec3 colors[6] = {color, color, color, color, color, color};
    return make_box(half_extents, colors);
}

} // namespace plato::render
