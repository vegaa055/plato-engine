// Meshes that joints move (ADR 0044): puts each vertex where they have it, once a frame for each
// instance, before anything is culled or drawn. What comes out is a mesh like any other, so
// culling, shadows and drawing know nothing of joints.
//
//   cs_vertices   the vertices, in the mesh's own space
//   cs_meshlets   the spheres round its meshlets, which culling asks by, from those
import geometry;

/// From the mesh's space to where a joint has it: the rows of a 3x4.
struct Joint {
    float4 x;
    float4 y;
    float4 z;
};

/// Must match render::SkinConstants (64 bytes).
struct SkinConstants {
    Vertex* vertices;
    SkinVertex* skin;
    Joint* joints;
    Vertex* moved;
    Meshlet* meshlets;       // of the level that is drawn
    Meshlet* moved_meshlets;
    uint* indices;           // the page's index buffer
    uint vertex_count;
    uint meshlet_count;
};
[[vk::push_constant]] SkinConstants constants;

[shader("compute")]
[numthreads(64, 1, 1)]
void cs_vertices(uint3 id : SV_DispatchThreadID) {
    if (id.x >= constants.vertex_count) {
        return;
    }
    Vertex vertex = constants.vertices[id.x];
    const SkinVertex skin = constants.skin[id.x];
    float4 x = 0.0;
    float4 y = 0.0;
    float4 z = 0.0;
    [unroll]
    for (uint i = 0; i < 4; ++i) {
        const float weight = float((skin.weights >> (8 * i)) & 0xFF) / 255.0;
        const Joint joint = constants.joints[(skin.joints >> (8 * i)) & 0xFF];
        x += joint.x * weight;
        y += joint.y * weight;
        z += joint.z * weight;
    }
    const float4 position = float4(vertex.px, vertex.py, vertex.pz, 1.0);
    const float3 normal = float3(vertex.nx, vertex.ny, vertex.nz);
    // Joints that do not stretch turn normals as they turn everything.
    const float3 turned = normalize(float3(dot(x.xyz, normal), dot(y.xyz, normal),
                                           dot(z.xyz, normal)) + float3(0.0, 1e-20, 0.0));
    vertex.px = dot(x, position);
    vertex.py = dot(y, position);
    vertex.pz = dot(z, position);
    vertex.nx = turned.x;
    vertex.ny = turned.y;
    vertex.nz = turned.z;
    constants.moved[id.x] = vertex;
}

float3 corner(uint index) {
    Vertex* vertex = constants.moved + constants.indices[index];
    return float3(vertex->px, vertex->py, vertex->pz);
}

[shader("compute")]
[numthreads(16, 1, 1)]
void cs_meshlets(uint3 id : SV_DispatchThreadID) {
    if (id.x >= constants.meshlet_count) {
        return;
    }
    Meshlet meshlet = constants.meshlets[id.x];
    float3 low = corner(meshlet.first_index);
    float3 high = low;
    for (uint i = 1; i < meshlet.index_count; ++i) {
        const float3 p = corner(meshlet.first_index + i);
        low = min(low, p);
        high = max(high, p);
    }
    const float3 middle = (low + high) * 0.5;
    float farthest = 0.0;
    for (uint i = 0; i < meshlet.index_count; ++i) {
        const float3 away = corner(meshlet.first_index + i) - middle;
        farthest = max(farthest, dot(away, away));
    }
    meshlet.sphere = float4(middle, sqrt(farthest));
    constants.moved_meshlets[id.x] = meshlet; // nobody asks by its cone
}
