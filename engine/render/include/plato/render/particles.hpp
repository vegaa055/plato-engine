// Particle clouds to draw (ADR 0034): the GPU buffers something else keeps up to date
// (plato::particles), and how to show them. The renderer only reads them.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/vulkan.hpp>

namespace plato::render {

/// Mirrors ParticlePlace in shaders/lib/particle.slang. In the cloud's own units: `scale`
/// metres, and one step of its solver.
struct ParticlePlace {
    vec3 position{0.0F}; ///< from the cloud's origin
    f32 gm = 0.0F;       ///< 0: a tracer
};
static_assert(sizeof(ParticlePlace) == 16);

/// Mirrors ParticleMotion in shaders/lib/particle.slang.
struct ParticleMotion {
    vec3 velocity{0.0F};
    u32 color = 0; ///< linear RGBA, 8 bits each, red lowest; 0: not drawn
    vec3 acceleration{0.0F};
    u32 reserved0 = 0;
    vec3 low{0.0F}; ///< position's rounding error: the place is position + low
    u32 reserved1 = 0;
};
static_assert(sizeof(ParticleMotion) == 48);

/// A cloud in a frame. Its buffers must live until the GPU has finished the frame, and
/// their latest writes be made visible to vertex shaders on the graphics queue.
struct ParticleView {
    VkDeviceAddress places = 0;  ///< ParticlePlace[count]
    VkDeviceAddress motions = 0; ///< ParticleMotion[count]
    u32 count = 0;
    dvec3 position{0.0};                   ///< of the cloud's origin, where the camera's is given
    dquat orientation{1.0, 0.0, 0.0, 0.0}; ///< of its axes
    f64 scale = 1.0;                       ///< metres per unit
    f32 ahead = 0.0F;       ///< show them this many steps from where the buffers have them
    f32 size = 1.5F;        ///< a sprite's radius, pixels
    f32 brightness = 0.25F; ///< of its middle; overlapping ones add up
    /// They shine by the sun's light: they go out in a planet's shadow (SpaceView).
    bool sunlit = false;
};

} // namespace plato::render
