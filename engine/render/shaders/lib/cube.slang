// The faces of a cube map, for shaders that draw them.
module cube;

/// The direction through `st` (each in [-1, 1], t down the image) on cube face `face` (+x, -x,
/// +y, -y, +z, -z), as Vulkan samples cube maps. render::cube_direction is its twin.
public float3 cube_direction(uint face, float2 st) {
    switch (face) {
    case 0: return float3(1.0, -st.y, -st.x);
    case 1: return float3(-1.0, -st.y, st.x);
    case 2: return float3(st.x, 1.0, st.y);
    case 3: return float3(st.x, -1.0, -st.y);
    case 4: return float3(st.x, -st.y, 1.0);
    default: return float3(-st.x, -st.y, -1.0);
    }
}
