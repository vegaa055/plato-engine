// Shapes as data: a definition that names a generator and its parameters, so meshes
// live in asset files, hot-reload, and are tuned in the inspector like anything else.
//
//   assets/sandbox/meshes/asteroid_1.shape.json
//   {
//     "$type": "plato.Shape@1",
//     "$id": "sandbox.meshes.asteroid_1",
//     "kind": "asteroid",
//     "size": [1, 0.8, 0.9],
//     "detail": 2,
//     "color": [0.42, 0.39, 0.36],
//     "asteroid": { "seed": 7, "craters": 14 }
//   }
//
//   auto mesh = geometry::generate(shape);   // Result<MeshData>
//
// kind      what           detail means
// box       make_box       (unused)
// uv_sphere make_uv_sphere segments around (3-256); rings: half as many (at least 2)
// icosphere make_icosphere subdivisions (0-7)
// cylinder  make_cylinder  segments around (3-256)
// asteroid  make_asteroid  subdivisions (0-7)
#pragma once

#include <plato/core/result.hpp>
#include <plato/geometry/asteroid.hpp>
#include <plato/geometry/mesh_data.hpp>

#include <string>
#include <vector>

namespace plato::reflect {
class TypeRegistry;
}

namespace plato::geometry {

/// plato.Shape@1.
struct ShapeDef {
    std::string kind = "box";
    vec3 size{1.0F}; ///< full extents, metres
    u32 detail = 2;
    bool flat = true; ///< flat shading (faceted) rather than smooth
    vec3 color{0.8F}; ///< linear RGB
    /// Box only: a colour per face, +x, -x, +y, -y, +z, -z. Empty: `color` everywhere.
    std::vector<vec3> face_colors = {};
    AsteroidParams asteroid = {}; ///< asteroid only

    [[nodiscard]] Result<> validate() const;
};

/// Builds the shape's mesh. Fails, saying why, for a definition validate() refuses.
[[nodiscard]] Result<MeshData> generate(const ShapeDef& shape);

/// Registers plato.Shape, plato.AsteroidShape and plato.ImportedMesh with reflect.
Result<> register_types(reflect::TypeRegistry& types);

} // namespace plato::geometry
