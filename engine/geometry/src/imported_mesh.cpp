#include <plato/geometry/imported_mesh.hpp>

#include <cmath>
#include <filesystem>

namespace plato::geometry {

Result<> ImportedMeshDef::validate() const {
    if (source.empty()) {
        return fail(ErrorCode::InvalidData, "source must name a .gltf or .glb file");
    }
    const std::string extension = std::filesystem::path(source).extension().string();
    if (extension != ".gltf" && extension != ".glb") {
        return fail(ErrorCode::InvalidData, "source '{}' is not a .gltf or .glb file", source);
    }
    // Rooted ("/a.glb") or on a drive ("C:a.glb") is not relative either, though on
    // Windows neither is absolute.
    if (const std::filesystem::path path(source);
        path.has_root_name() || path.has_root_directory()) {
        return fail(ErrorCode::InvalidData,
                    "source '{}' must be relative to the definition's folder", source);
    }
    if (!(scale > 0.0F) || !std::isfinite(scale)) {
        return fail(ErrorCode::InvalidData, "scale must be positive, not {}", scale);
    }
    if (up != "y" && up != "z") {
        return fail(ErrorCode::InvalidData, "up must be \"y\" or \"z\", not \"{}\"", up);
    }
    if (!(color.r >= 0.0F && color.g >= 0.0F && color.b >= 0.0F)) {
        return fail(ErrorCode::InvalidData, "color must be 0 or more");
    }
    if (!(simplify > 0.0F && simplify <= 1.0F)) {
        return fail(ErrorCode::InvalidData,
                    "simplify keeps a share of the triangles: (0, 1], not {}", simplify);
    }
    if (!(simplify_error >= 0.0F && simplify_error <= 1.0F)) {
        return fail(ErrorCode::InvalidData, "simplify_error must be 0-1, not {}", simplify_error);
    }
    return {};
}

} // namespace plato::geometry
