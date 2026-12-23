#include "ground_shape.hpp"

#include <Jolt/Physics/Collision/Shape/MeshShape.h>

#include <utility>

namespace plato::physics::detail {

Result<GroundShape> make_ground_shape(const terrain::Surface& surface, const terrain::PatchKey& key,
                                      JobSystem* jobs) {
    const terrain::GroundMesh mesh = terrain::make_ground_mesh(surface, key, jobs);
    JPH::VertexList vertices;
    vertices.reserve(mesh.vertices.size());
    for (const vec3& v : mesh.vertices) {
        vertices.push_back(JPH::Float3(v.x, v.y, v.z));
    }
    JPH::IndexedTriangleList triangles;
    triangles.reserve(mesh.indices.size() / 3);
    for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const JPH::uint32 rim = i / 3 >= mesh.own ? 1 : 0;
        triangles.push_back(JPH::IndexedTriangle(mesh.indices[i], mesh.indices[i + 1],
                                                 mesh.indices[i + 2], 0, rim));
    }
    JPH::MeshShapeSettings settings(std::move(vertices), std::move(triangles));
    settings.mPerTriangleUserData = true; // 1: of the rim
    settings.mBuildQuality = JPH::MeshShapeSettings::EBuildQuality::FavorBuildSpeed;
    const JPH::ShapeSettings::ShapeResult result = settings.Create();
    if (result.HasError()) {
        return fail(ErrorCode::InvalidData, "Jolt refused a patch of ground: {}",
                    result.GetError().c_str());
    }
    return GroundShape{.shape = result.Get(), .origin = mesh.origin};
}

bool on_rim(const JPH::Shape& shape, const JPH::SubShapeID& triangle) {
    return static_cast<const JPH::MeshShape&>(shape).GetTriangleUserData(triangle) != 0;
}

} // namespace plato::physics::detail
