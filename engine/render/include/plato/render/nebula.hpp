// Nebulae with depth (ADR 0043): clouds of gas and dust in space that the camera can fly up to
// and through. (The sky's nebula, in environment.hpp, is a painting at infinity.)
//
//   assets/nebulae/example.nebula.json
//   {
//     "$type": "plato.Nebula@1",
//     "$id": "nebulae.example",
//     "seed": 4, "feature": 0.45, "thickness": 3,
//     "gas_color": [1, 0.25, 0.3], "hot_color": [0.2, 0.75, 0.7], "glow": 1.5,
//     "stars": [ { "position": [0, 0.05, 0], "color": [0.7, 0.8, 1], "brightness": 1 } ]
//   }
//
// Gas glows where stars make it; dust scatters their light, and hides what is behind it,
// stars and gas alike. The GPU works the cloud out once, into a volume of light and
// thickness; the picture then marches through that along each view ray.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <vector>

namespace plato::render {

/// A star that lights a nebula. Lengths are in the nebula's radii.
struct NebulaStar {
    vec3 position{0.0F};
    vec3 color{1.0F};
    f32 brightness = 1.0F; ///< of the dust facing it a tenth of the radius away
    bool operator==(const NebulaStar&) const = default;
};

/// plato.Nebula@1.
struct NebulaDef {
    static constexpr usize max_stars = 8;

    u32 seed = 1;
    f32 feature = 0.5F;    ///< the size of its largest folds, in radii
    f32 raggedness = 0.6F; ///< 0 smooth to 1 torn into wisps
    f32 hollow = 0.15F;    ///< radius of the space its stars have cleared around them, in radii
    f32 thickness = 2.0F;  ///< optical depth of its dust from the middle to the edge
    vec3 dust_color{0.75F, 0.55F, 0.4F}; ///< of the starlight that dust meets, what it scatters
    vec3 gas_color{1.0F, 0.22F, 0.28F};  ///< the gas's glow
    vec3 hot_color{0.25F, 0.8F, 0.75F};  ///< the same near a star
    f32 glow = 1.0F;                     ///< how bright that is
    std::vector<NebulaStar> stars{};

    /// At most max_stars stars, everything in range.
    [[nodiscard]] Result<> validate() const;
    bool operator==(const NebulaDef&) const = default;
};

} // namespace plato::render
