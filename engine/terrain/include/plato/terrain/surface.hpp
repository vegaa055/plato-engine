// Surface: a TerrainDef ready to be asked how high the ground is.
//
//   auto surface = terrain::load_surface(def, definition_file);   // reads the heightmap
//   const f64 metres = (*surface)->height(direction);
//
// The same definition gives the same ground everywhere: seeded noise (plato/core/noise.hpp)
// in double precision. A Surface never changes, so any number of threads may ask at once.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/terrain/terrain_def.hpp>

#include <filesystem>
#include <memory>
#include <vector>

namespace plato::terrain {

/// The heights a TerrainHeightmap's file holds, metres.
struct Heightmap {
    u32 width = 0;
    u32 height = 0;
    std::vector<f32> metres; ///< row by row from the north

    /// Bicubic (Catmull-Rom) in a direction from the planet's centre.
    [[nodiscard]] f64 sample(const dvec3& direction) const noexcept;
};

[[nodiscard]] Result<Heightmap> read_heightmap(const TerrainHeightmap& def,
                                               const std::filesystem::path& file);

class Surface {
public:
    /// `heightmap`: what the definition's file holds, if it names one.
    [[nodiscard]] static Result<std::shared_ptr<const Surface>> create(TerrainDef def,
                                                                       Heightmap heightmap = {});

    [[nodiscard]] const TerrainDef& def() const noexcept { return def_; }

    /// The ground's height above the radius, metres, under any water. `direction`: unit.
    [[nodiscard]] f64 ground(const dvec3& direction) const noexcept;
    /// The surface's: the ground, or the water over it.
    [[nodiscard]] f64 height(const dvec3& direction) const noexcept;
    /// What it looks like where the ground is `ground` metres high, as
    /// geometry::TerrainVertex::color holds it.
    [[nodiscard]] u32 color(const dvec3& direction, f64 ground) const noexcept;

    /// Metres above the radius that the surface stays between (counting on no more than two
    /// craters of a size on top of each other).
    [[nodiscard]] f64 lowest() const noexcept { return lowest_; }
    [[nodiscard]] f64 highest() const noexcept { return highest_; }
    /// About how far the surface may stray from vertices `spacing` metres apart.
    [[nodiscard]] f64 unresolved(f64 spacing) const noexcept;
    /// More than the surface rises over `distance` metres along it, anywhere: from the
    /// steepest each layer can be, so usually several times more.
    [[nodiscard]] f64 rise(f64 distance) const noexcept;

private:
    enum class Kind : u8 { Fbm, Ridged, Craters };

    Surface() = default;

    TerrainDef def_;
    std::vector<Kind> kinds_; ///< the layers'
    Heightmap heightmap_;
    f64 lowest_ = 0.0;
    f64 highest_ = 0.0;
};

/// The definition's surface, its heightmap read from beside `definition_file`.
[[nodiscard]] Result<std::shared_ptr<const Surface>>
load_surface(const TerrainDef& def, const std::filesystem::path& definition_file);

} // namespace plato::terrain
