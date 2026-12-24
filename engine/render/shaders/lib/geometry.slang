// What the GPU draws meshes by (ADR 0042): the same for the shader that chooses the draws
// (cull.slang) and those that are drawn with (mesh.slang). Must match mesh_pass.hpp.
module geometry;

/// Must match geometry::Vertex (44 bytes).
public struct Vertex {
    public float px, py, pz;
    public float nx, ny, nz;
    public float r, g, b;
    public float u, v;
};

/// Must match geometry::SkinVertex (8 bytes): four bytes each, the lowest first.
public struct SkinVertex {
    public uint joints;
    public uint weights;
};

/// Must match render::GpuMeshlet (48 bytes).
public struct Meshlet {
    public float4 sphere; // xyz: middle, in the mesh's space; w: radius
    public float4 cone;   // xyz: axis; w: cutoff
    public uint first_index; // in the page's index buffer
    public uint index_count;
    public uint2 reserved;
};

/// Must match render::GpuMeshRecord (16 bytes).
public struct MeshRecord {
    public Vertex* vertices;
    public Meshlet* meshlets;
};

/// Must match render::GpuInstance (128 bytes).
public struct GpuInstance {
    public float4 world_x;  // rows of the camera-relative world-from-object 3x4
    public float4 world_y;
    public float4 world_z;
    public float4 normal_x; // xyz: columns of the world-space normal matrix, which are the
    public float4 normal_y; // rows of object-from-world; w: what the position (world_x.w,
    public float4 normal_z; // world_y.w, world_z.w) lost when it was rounded to floats
    public float4 tint;     // rgb: multiplies the vertex colour
    public uint material;   // index into the frame's material table
    public uint mesh;       // index into the frame's meshes
    public float bulge;     // how far inside of the surface that it stands for the mesh is, m
    public uint reserved;
};

/// Must match render::GpuMaterial.
public struct GpuMaterial {
    public float4 base_color; // rgb
    public float4 emissive;   // rgb
    public float4 params;     // x: roughness, y: metallic, z: specular, w: shininess
    public uint4 textures;    // numbers in the table, or no_texture: base colour; normals;
                              // occlusion, roughness and metalness; emitted light
    public float4 mapping;    // xy: the textures' repeats, z: strength of the normals, w: the
                              // shading model
};
public static const uint no_texture = 0xFFFFFFFF;
