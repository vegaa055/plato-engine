// Where the Sun, the Moon and the planets are (ADR 0037).
//
// NASA's CSPICE reads the numbers from JPL's DE440 ephemeris: positions good to metres for
// the Moon, some hundred metres for the inner planets, and tens of kilometres for the outer
// ones, from 1849 to 2150. The build fetches the data files ("kernels") into
// <bin>/kernels.
//
// Bodies go by their SPICE names, in any case: "Sun", "Earth", "Moon", "Mercury" ...
// "Pluto", "Earth barycenter" (of the Earth and the Moon), "solar system barycenter". From
// Mars on the ephemeris has only the centre of mass of a planet and its moons, which stands
// for the planet: centimetres away for Mars, up to some hundred kilometres for the giants
// and 2,100 km for Pluto.
//
// Everything is in metres, seconds and the engine's axes (core/celestial_axes.hpp), as they
// are at that moment: no light time, no aberration.
//
// CSPICE keeps its state in globals, so there is one Ephemeris at a time; its calls may come
// from any thread and take turns.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/sim/frame_tree.hpp>

#include <filesystem>
#include <string_view>

namespace plato::astro {

/// How a body is turned, and turns.
struct Spin {
    /// The body's axes: +y its north pole, +x its prime meridian on the equator.
    dquat orientation{1.0, 0.0, 0.0, 0.0};
    dvec3 angular_velocity{0.0}; ///< rad/s
};

class Ephemeris {
public:
    /// Reads the kernels in `folder`. Fails if one is missing or another Ephemeris is open.
    [[nodiscard]] static Result<Ephemeris> open(const std::filesystem::path& folder);

    Ephemeris(Ephemeris&& other) noexcept;
    Ephemeris& operator=(Ephemeris&&) = delete;
    Ephemeris(const Ephemeris&) = delete;
    Ephemeris& operator=(const Ephemeris&) = delete;
    ~Ephemeris();

    /// Where `body` is and how it moves, from `from`, `tdb` seconds after J2000.
    [[nodiscard]] Result<sim::StateVector> state(std::string_view body, std::string_view from,
                                                 f64 tdb) const;
    /// The IAU's model of its rotation: good to about 0.1 degrees for the Earth and Moon.
    [[nodiscard]] Result<Spin> spin(std::string_view body, f64 tdb) const;
    /// G times its mass, m^3/s^2: from Mars on, with its moons' (as state()).
    [[nodiscard]] Result<f64> gm(std::string_view body) const;

private:
    Ephemeris() = default;
    bool open_ = false;
};

} // namespace plato::astro
