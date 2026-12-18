#include <plato/geometry/imported_mesh.hpp>
#include <plato/geometry/primitives.hpp>
#include <plato/geometry/shape.hpp>
#include <plato/reflect/registry.hpp>

#include <array>
#include <string_view>

namespace plato::geometry {

namespace {

constexpr std::array<std::string_view, 5> kinds = {"box", "uv_sphere", "icosphere", "cylinder",
                                                   "asteroid"};

Shading shading_of(const ShapeDef& shape) {
    return shape.flat ? Shading::Flat : Shading::Smooth;
}

} // namespace

Result<> ShapeDef::validate() const {
    if (std::ranges::find(kinds, kind) == kinds.end()) {
        return fail(ErrorCode::InvalidData,
                    "unknown kind '{}' (box, uv_sphere, icosphere, cylinder or asteroid)", kind);
    }
    if (!(size.x > 0.0F && size.y > 0.0F && size.z > 0.0F)) {
        return fail(ErrorCode::InvalidData, "size must be positive on every axis");
    }
    if (kind == "uv_sphere" || kind == "cylinder") {
        if (detail < 3 || detail > 256) {
            return fail(ErrorCode::InvalidData, "a {} needs a detail (segments) of 3-256, not {}",
                        kind, detail);
        }
    } else if ((kind == "icosphere" || kind == "asteroid") && detail > max_icosphere_subdivisions) {
        return fail(ErrorCode::InvalidData, "a {} needs a detail (subdivisions) of 0-{}, not {}",
                    kind, max_icosphere_subdivisions, detail);
    }
    if (!face_colors.empty() && (kind != "box" || face_colors.size() != 6)) {
        return fail(ErrorCode::InvalidData, "face_colors is for boxes, and needs 6 colours");
    }
    if (auto valid = asteroid.validate(); !valid) {
        return fail(valid.error().code, "asteroid: {}", valid.error().message);
    }
    return {};
}

Result<MeshData> generate(const ShapeDef& shape) {
    if (auto valid = shape.validate(); !valid) {
        return std::unexpected(std::move(valid.error()));
    }
    const Shading shading = shading_of(shape);
    if (shape.kind == "box") {
        if (shape.face_colors.size() == 6) {
            const vec3 colors[6] = {shape.face_colors[0], shape.face_colors[1],
                                    shape.face_colors[2], shape.face_colors[3],
                                    shape.face_colors[4], shape.face_colors[5]};
            return make_box(shape.size, colors);
        }
        return make_box(shape.size, shape.color);
    }
    if (shape.kind == "uv_sphere") {
        return make_uv_sphere(shape.size, shape.detail, std::max(shape.detail / 2, 2U), shape.color,
                              shading);
    }
    if (shape.kind == "icosphere") {
        return make_icosphere(shape.size, shape.detail, shape.color, shading);
    }
    if (shape.kind == "cylinder") {
        return make_cylinder(shape.size, shape.detail, shape.color, shading);
    }
    return make_asteroid(shape.size, shape.detail, shape.asteroid, shape.color, shading);
}

Result<> register_types(reflect::TypeRegistry& types) {
    if (auto added = types.add<AsteroidParams>("plato.AsteroidShape"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    if (auto added = types.add<ShapeDef>("plato.Shape"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    if (auto added = types.add<ImportedMeshDef>("plato.ImportedMesh"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    return {};
}

} // namespace plato::geometry
