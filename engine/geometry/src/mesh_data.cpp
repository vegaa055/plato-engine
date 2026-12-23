#include <plato/geometry/mesh_data.hpp>

#include <algorithm>
#include <map>
#include <tuple>

namespace plato::geometry {

void flatten(MeshData& mesh) {
    MeshData flat;
    flat.vertices.reserve(mesh.indices.size());
    flat.indices.reserve(mesh.indices.size());
    for (usize t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const Vertex& a = mesh.vertices[mesh.indices[t]];
        const Vertex& b = mesh.vertices[mesh.indices[t + 1]];
        const Vertex& c = mesh.vertices[mesh.indices[t + 2]];
        const vec3 cross = glm::cross(b.position - a.position, c.position - a.position);
        const f32 length = glm::length(cross);
        if (!(length > 1e-12F)) {
            continue; // degenerate: no face, no normal
        }
        const vec3 normal = cross / length;
        const vec3 color = (a.color + b.color + c.color) / 3.0F;
        const auto base = static_cast<u32>(flat.vertices.size());
        for (usize k = 0; k < 3; ++k) {
            const Vertex& v = mesh.vertices[mesh.indices[t + k]];
            flat.vertices.push_back(
                {.position = v.position, .normal = normal, .color = color, .uv = v.uv});
            if (!mesh.skin.empty()) {
                flat.skin.push_back(mesh.skin[mesh.indices[t + k]]);
            }
        }
        flat.indices.insert(flat.indices.end(), {base, base + 1, base + 2});
    }
    mesh = std::move(flat);
}

void compute_smooth_normals(MeshData& mesh) {
    std::vector<dvec3> sums(mesh.vertices.size(), dvec3(0.0));
    for (usize t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const u32 i[3] = {mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]};
        const dvec3 a(mesh.vertices[i[0]].position);
        const dvec3 b(mesh.vertices[i[1]].position);
        const dvec3 c(mesh.vertices[i[2]].position);
        const dvec3 weighted = glm::cross(b - a, c - a); // length: twice the area
        for (const u32 index : i) {
            sums[index] += weighted;
        }
    }
    for (usize v = 0; v < mesh.vertices.size(); ++v) {
        const f64 length = glm::length(sums[v]);
        mesh.vertices[v].normal = length > 0.0 ? vec3(sums[v] / length) : vec3(0.0F, 1.0F, 0.0F);
    }
}

Bounds bounds(const MeshData& mesh) {
    Bounds result;
    if (mesh.vertices.empty()) {
        return result;
    }
    result.min = result.max = mesh.vertices.front().position;
    f32 radius_squared = 0.0F;
    for (const Vertex& v : mesh.vertices) {
        result.min = glm::min(result.min, v.position);
        result.max = glm::max(result.max, v.position);
        radius_squared = std::max(radius_squared, glm::dot(v.position, v.position));
    }
    result.radius = std::sqrt(radius_squared);
    return result;
}

f64 signed_volume(const MeshData& mesh) {
    f64 six_volume = 0.0;
    for (usize t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const dvec3 a(mesh.vertices[mesh.indices[t]].position);
        const dvec3 b(mesh.vertices[mesh.indices[t + 1]].position);
        const dvec3 c(mesh.vertices[mesh.indices[t + 2]].position);
        six_volume += glm::dot(a, glm::cross(b, c));
    }
    return six_volume / 6.0;
}

bool is_closed(const MeshData& mesh) {
    // Weld by exact position: generators place shared corners at identical floats.
    using Key = std::tuple<f32, f32, f32>;
    std::map<Key, u32> welded;
    std::vector<u32> id(mesh.vertices.size());
    for (usize v = 0; v < mesh.vertices.size(); ++v) {
        const vec3& p = mesh.vertices[v].position;
        id[v] =
            welded.try_emplace(Key{p.x, p.y, p.z}, static_cast<u32>(welded.size())).first->second;
    }
    std::map<std::pair<u32, u32>, int> edges; // directed edge -> count
    for (usize t = 0; t + 2 < mesh.indices.size(); t += 3) {
        for (usize k = 0; k < 3; ++k) {
            const u32 from = id[mesh.indices[t + k]];
            const u32 to = id[mesh.indices[t + (k + 1) % 3]];
            if (from == to) {
                return false; // a degenerate edge
            }
            ++edges[{from, to}];
        }
    }
    return !edges.empty() && std::ranges::all_of(edges, [&](const auto& entry) {
        const auto& [edge, count] = entry;
        const auto opposite = edges.find({edge.second, edge.first});
        return count == 1 && opposite != edges.end() && opposite->second == 1;
    });
}

} // namespace plato::geometry
