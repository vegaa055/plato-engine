// Astronomers' axes and the engine's (ADR 0037).
//
// Astronomers' axes are z-up; the engine is y-up: their (x, y, z) is (x, z, -y) here. In a
// world of the real sky, +x is towards the vernal equinox of J2000 and +y towards the
// ecliptic's north pole, so the planets go round near the x-z plane, as sim/orbit.hpp's
// elements expect. Star catalogues and planets' poles are in equatorial axes (ICRS), tilted
// from the ecliptic by the obliquity.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

#include <cmath>

namespace plato {

/// The angle between the Earth's equator and the ecliptic at J2000: 84381.448 arcseconds,
/// as SPICE's ECLIPJ2000 has it.
inline constexpr f64 obliquity_j2000 = 84381.448 * (3.14159265358979323846 / (180.0 * 3600.0));

/// A vector in z-up axes, in the engine's.
[[nodiscard]] constexpr dvec3 from_z_up(const dvec3& v) noexcept {
    return dvec3(v.x, v.z, -v.y);
}

/// A vector in equatorial axes (ICRS or J2000: 0.02 arcseconds apart), in the engine's.
[[nodiscard]] inline dvec3 from_equatorial(const dvec3& v) noexcept {
    const f64 c = std::cos(obliquity_j2000);
    const f64 s = std::sin(obliquity_j2000);
    return from_z_up(dvec3(v.x, c * v.y + s * v.z, c * v.z - s * v.y));
}

/// The direction of a right ascension and declination, radians.
[[nodiscard]] inline dvec3 from_equatorial(f64 right_ascension, f64 declination) noexcept {
    return from_equatorial(dvec3(std::cos(declination) * std::cos(right_ascension),
                                 std::cos(declination) * std::sin(right_ascension),
                                 std::sin(declination)));
}

} // namespace plato
