// Atmospheres (ADR 0043): the air around a planet, which scatters the sun's light: the sky seen
// from the ground, the bright rim seen from orbit, the haze over what is far, the red of a
// low sun.
//
//   assets/atmospheres/earth.atmosphere.json
//   {
//     "$type": "plato.Atmosphere@1",
//     "$id": "atmospheres.earth",
//     "height": 100000,
//     "rayleigh": [5.802e-6, 13.558e-6, 33.1e-6], "rayleigh_height": 8000,
//     "mie": [3.996e-6, 3.996e-6, 3.996e-6], "mie_height": 1200
//   }
//
// The model is S. Hillaire's ("A Scalable and Production Ready Sky and Atmosphere Rendering
// Technique"): air (Rayleigh) and dust (Mie), each thinning exponentially with height, and a
// layer that only absorbs (ozone). Three small tables, worked out here once for a definition
// and a planet's radius, hold what a point cannot work out for itself in a shader: how much
// sunlight reaches it through the air, the light that was scattered more than once, and the
// light the whole sky casts on the ground. The shaders (lib/space.slang) march along each
// view ray with them.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <vector>

namespace plato::render {

/// plato.Atmosphere@1. Colours are red, green and blue light; coefficients are what a metre
/// of the air at the ground does.
struct AtmosphereDef {
    f32 height = 100'000.0F; ///< m above the ground; there is nothing beyond
    /// Scattered by molecules, 1/m: blue most.
    vec3 rayleigh{5.802e-6F, 13.558e-6F, 33.1e-6F};
    f32 rayleigh_height = 8'000.0F; ///< m over which they thin by a factor e
    /// Scattered and swallowed by dust or droplets, 1/m.
    vec3 mie{3.996e-6F};
    vec3 mie_absorption{4.4e-7F};
    f32 mie_height = 1'200.0F; ///< m
    f32 mie_forward = 0.8F;    ///< how much dust scatters onwards: 0 every way alike, to 0.99
    /// Swallowed by a layer (Earth's ozone), 1/m in its middle.
    vec3 absorption{0.65e-6F, 1.881e-6F, 0.085e-6F};
    f32 absorption_altitude = 25'000.0F; ///< m: its middle
    f32 absorption_width = 15'000.0F;    ///< m from there to where it ends
    vec3 ground_color{0.2F};             ///< what the ground gives back to the air, on average
    /// The share of the sun's light that the air bends into the planet's shadow: what makes an
    /// eclipsed moon red. The real one is a hundredth of a thousandth.
    vec3 refracted{0.0F};

    /// Heights above zero, coefficients and colours in range.
    [[nodiscard]] Result<> validate() const;
    bool operator==(const AtmosphereDef&) const = default;
};

/// What the shaders look up, for one definition around a planet of one radius.
struct AtmosphereTables {
    // Of the sunlight that enters the air, what reaches a height, by the height and the
    // sun's elevation.
    static constexpr u32 through_mus = 128;
    static constexpr u32 through_heights = 48;
    // The two others, by the same.
    static constexpr u32 light_mus = 32;
    static constexpr u32 light_heights = 24;

    std::vector<vec4> through;  ///< rgb: 0-1
    std::vector<vec4> multiple; ///< rgb: light scattered twice or more, from every way alike
    std::vector<vec4> gathered; ///< rgb: what a white surface facing up shows of the sky
};

/// The air around a planet of `radius` m: works its tables out, and what the shaders do with
/// them (for tests, and for whoever needs the sky's light on the CPU).
class Air {
public:
    Air(const AtmosphereDef& def, f64 radius);

    [[nodiscard]] const AtmosphereTables& tables() const noexcept { return tables_; }
    [[nodiscard]] f64 radius() const noexcept { return radius_; }
    [[nodiscard]] f64 top() const noexcept { return top_; }

    /// What a metre does at `altitude` m.
    struct Medium {
        vec3 rayleigh; ///< scattered, 1/m
        vec3 mie;
        vec3 extinction; ///< scattered or swallowed
    };
    [[nodiscard]] Medium medium(f64 altitude) const noexcept;

    /// The share of the light that gets from outside to a point `distance` m from the
    /// planet's middle, from where the angle to straight up has cosine `mu`; the planet
    /// itself is not in the way. By the table, or worked out (slowly, exactly).
    [[nodiscard]] vec3 through(f64 distance, f64 mu) const noexcept;
    [[nodiscard]] vec3 through_exact(f64 distance, f64 mu, u32 steps = 256) const noexcept;

    /// Along the ray from `from` (from the planet's middle, m) in the unit direction
    /// `direction`, up to `length` m or the ground: the light scattered towards `from`, for a
    /// sun at `to_sun` that lights a white surface facing it to 1; and how much of what is
    /// behind comes through. What air.slang's shaders do.
    struct Seen {
        vec3 light{0.0F};
        vec3 through{1.0F};
    };
    [[nodiscard]] Seen look(const dvec3& from, const dvec3& direction, f64 length,
                            const dvec3& to_sun, u32 steps = 20) const noexcept;

    /// What a white surface facing up at `distance` from the middle shows of the sky's light.
    [[nodiscard]] vec3 gathered(f64 distance, f64 mu) const noexcept;

private:
    [[nodiscard]] Seen march(const dvec3& from, const dvec3& direction, f64 length,
                             const dvec3& to_sun, u32 steps, bool alike, vec3* again) const;
    void make_through();
    void make_multiple();
    void make_gathered();

    AtmosphereDef def_;
    f64 radius_;
    f64 top_;
    AtmosphereTables tables_;
};

} // namespace plato::render
