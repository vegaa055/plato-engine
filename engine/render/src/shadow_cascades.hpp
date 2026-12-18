// Shadow cascades: where each shadow map looks, for a camera and a sun. Internal to
// plato::render; plain math, tested without a GPU.
//
// The shadow distance is split into slices along the view (practical split: a blend of
// even and logarithmic). Each cascade covers the bounding sphere of its slice of the
// view frustum, seen orthographically from the sun:
//
//   - A sphere's size does not change as the camera turns, and its centre is snapped to
//     whole shadow-map texels in absolute (double-precision) light space, so as the
//     camera moves and turns the map's texels stay put on the world and edges do not
//     shimmer.
//   - Depth is reverse-Z like the main view: 1 nearest the sun, 0 at the far side of the
//     sphere. The near side reaches `caster_reach` metres past the sphere towards the
//     sun, so casters between the sun and the slice still cast into it.
//
// Matrices take camera-relative world positions (the renderer's frame), as the mesh
// shaders have them: clip x, y in [-1, 1] across the sphere, z the depth.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>
#include <plato/render/camera.hpp>
#include <plato/render/environment.hpp>

#include <array>

namespace plato::render {

inline constexpr u32 max_cascades = 4;

struct ShadowCascade {
    mat4 clip_from_world{1.0F}; ///< camera-relative world to the cascade's clip space
    vec3 clip_per_metre{0.0F};  ///< clip units a metre is along x, y and depth
    f32 texel = 0.0F;           ///< metres a shadow-map texel covers
    f32 radius = 0.0F;          ///< of the cascade's sphere, metres
    f32 far = 0.0F;             ///< its slice ends this far along the view, metres
};

struct CascadeSet {
    u32 count = 0; ///< 0: no shadows
    std::array<ShadowCascade, max_cascades> cascades{};
};

/// The view distances that bound `count` slices from `near` to `distance`: count + 1
/// values, the first `near` and the last `distance`. `split` blends even (0) and
/// logarithmic (1) spacing.
[[nodiscard]] std::array<f32, max_cascades + 1> cascade_splits(f32 near, f32 distance, u32 count,
                                                               f32 split) noexcept;

/// The cascades for `camera` (an `aspect`-wide view) lit by `lighting`, for square maps
/// of `map_size` texels. None when shadows are off, the map has no size, or the sun's
/// direction is zero.
[[nodiscard]] CascadeSet fit_cascades(const Camera& camera, f32 aspect, const Lighting& lighting,
                                      u32 map_size) noexcept;

/// Whether a sphere (camera-relative centre, radius in metres) can cast a shadow into
/// `cascade`: it overlaps the cascade's box, from the sun's side through its far side.
[[nodiscard]] bool caster_in_cascade(const ShadowCascade& cascade, vec3 centre,
                                     f32 radius) noexcept;

} // namespace plato::render
