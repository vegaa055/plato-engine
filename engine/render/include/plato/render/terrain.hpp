// Planet terrain to draw (ADR 0035): patches uploaded once (Renderer::create_terrain_patch)
// and which of them to show, chosen anew each frame (plato::terrain).
#pragma once

#include <plato/core/containers/handle.hpp>
#include <plato/core/math.hpp>
#include <plato/core/types.hpp>
#include <plato/geometry/terrain_patch.hpp>

#include <span>

namespace plato::render {

using TerrainPatchHandle = Handle<struct TerrainPatchTag>;

/// One patch to draw this frame.
struct TerrainPatchView {
    TerrainPatchHandle patch{};
    /// Metres from the camera over which it blends into its parent's shape. An end that is
    /// not past the start: it never does.
    f32 morph_start = 0.0F;
    f32 morph_end = 0.0F;
    /// Which edges have a patch one level coarser, or finer, across them: 1 the first x, 2
    /// the last, 4 the first y, 8 the last.
    u32 coarser = 0;
    u32 finer = 0;
    u32 level = 0; ///< for show_levels
};

/// A planet's terrain in a frame. Patches that no longer exist are skipped.
struct TerrainView {
    std::span<const TerrainPatchView> patches{};
    dvec3 position{0.0};                   ///< of the planet's centre, where the camera's is given
    dquat orientation{1.0, 0.0, 0.0, 0.0}; ///< of its axes
    f64 unit = 1.0;                        ///< metres per grid unit of its patches' vertices
    vec3 steep_color{0.2F};                ///< takes over between two slopes (rise over run)
    f32 steep_from = 0.5F;
    f32 steep_to = 0.9F;
    bool show_levels = false; ///< tint each level (debugging)
};

} // namespace plato::render
