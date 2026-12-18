// SI units and physical constants.
//
// Everything inside the engine is SI: metres, kilograms, seconds, radians.
// Literals convert *into* SI at the point of writing, for readability:
//
//   using namespace plato::literals;
//   const double orbit_radius = 1.0_AU;     // stored as metres
//   const double period       = 27.3_day;   // stored as seconds
#pragma once

#include <numbers>

namespace plato::constants {

// Exact by definition
inline constexpr double speed_of_light = 299'792'458.0;                            // m/s
inline constexpr double astronomical_unit = 149'597'870'700.0;                     // m (IAU 2012)
inline constexpr double day = 86'400.0;                                            // s
inline constexpr double julian_year = 365.25 * day;                                // s
inline constexpr double light_year = speed_of_light * julian_year;                 // m
inline constexpr double parsec = astronomical_unit * 648'000.0 / std::numbers::pi; // m

// Measured
inline constexpr double gravitational_constant = 6.67430e-11; // m^3 kg^-1 s^-2 (CODATA 2022)

// Gravitational parameters (GM) are known far more precisely than G or the masses alone,
// so the simulation works in GM wherever it can.
inline constexpr double gm_sun = 1.32712440018e20; // m^3/s^2
inline constexpr double gm_earth = 3.986004418e14; // m^3/s^2
inline constexpr double gm_moon = 4.9028000661e12; // m^3/s^2 (JPL DE430)

// The Earth and the Moon
inline constexpr double earth_equatorial_radius = 6'378'137.0; // m (WGS 84)
inline constexpr double earth_rotation_rate = 7.292115e-5;     // rad/s (IERS)
inline constexpr double sidereal_day = 86'164.0905;            // s
inline constexpr double moon_semi_major_axis = 384'399'000.0;  // m

} // namespace plato::constants

namespace plato::literals {

// clang-format off
// Length -> metres
consteval double operator""_mm(long double v) { return static_cast<double>(v) * 1e-3; }
consteval double operator""_mm(unsigned long long v) { return static_cast<double>(v) * 1e-3; }
consteval double operator""_m(long double v) { return static_cast<double>(v); }
consteval double operator""_m(unsigned long long v) { return static_cast<double>(v); }
consteval double operator""_km(long double v) { return static_cast<double>(v) * 1e3; }
consteval double operator""_km(unsigned long long v) { return static_cast<double>(v) * 1e3; }
consteval double operator""_Mm(long double v) { return static_cast<double>(v) * 1e6; }
consteval double operator""_Mm(unsigned long long v) { return static_cast<double>(v) * 1e6; }
consteval double operator""_Gm(long double v) { return static_cast<double>(v) * 1e9; }
consteval double operator""_Gm(unsigned long long v) { return static_cast<double>(v) * 1e9; }
consteval double operator""_AU(long double v) { return static_cast<double>(v) * constants::astronomical_unit; }
consteval double operator""_AU(unsigned long long v) { return static_cast<double>(v) * constants::astronomical_unit; }
consteval double operator""_ly(long double v) { return static_cast<double>(v) * constants::light_year; }
consteval double operator""_ly(unsigned long long v) { return static_cast<double>(v) * constants::light_year; }
consteval double operator""_pc(long double v) { return static_cast<double>(v) * constants::parsec; }
consteval double operator""_pc(unsigned long long v) { return static_cast<double>(v) * constants::parsec; }

// Time -> seconds
consteval double operator""_s(long double v) { return static_cast<double>(v); }
consteval double operator""_s(unsigned long long v) { return static_cast<double>(v); }
consteval double operator""_min(long double v) { return static_cast<double>(v) * 60.0; }
consteval double operator""_min(unsigned long long v) { return static_cast<double>(v) * 60.0; }
consteval double operator""_h(long double v) { return static_cast<double>(v) * 3'600.0; }
consteval double operator""_h(unsigned long long v) { return static_cast<double>(v) * 3'600.0; }
consteval double operator""_day(long double v) { return static_cast<double>(v) * constants::day; }
consteval double operator""_day(unsigned long long v) { return static_cast<double>(v) * constants::day; }
consteval double operator""_yr(long double v) { return static_cast<double>(v) * constants::julian_year; }
consteval double operator""_yr(unsigned long long v) { return static_cast<double>(v) * constants::julian_year; }

// Mass -> kilograms
consteval double operator""_g(long double v) { return static_cast<double>(v) * 1e-3; }
consteval double operator""_g(unsigned long long v) { return static_cast<double>(v) * 1e-3; }
consteval double operator""_kg(long double v) { return static_cast<double>(v); }
consteval double operator""_kg(unsigned long long v) { return static_cast<double>(v); }
consteval double operator""_tonne(long double v) { return static_cast<double>(v) * 1e3; }
consteval double operator""_tonne(unsigned long long v) { return static_cast<double>(v) * 1e3; }

// Speed -> metres per second
consteval double operator""_mps(long double v) { return static_cast<double>(v); }
consteval double operator""_mps(unsigned long long v) { return static_cast<double>(v); }
consteval double operator""_kmps(long double v) { return static_cast<double>(v) * 1e3; }
consteval double operator""_kmps(unsigned long long v) { return static_cast<double>(v) * 1e3; }

// Angle -> radians
consteval double operator""_deg(long double v) { return static_cast<double>(v) * std::numbers::pi / 180.0; }
consteval double operator""_deg(unsigned long long v) { return static_cast<double>(v) * std::numbers::pi / 180.0; }
consteval double operator""_rad(long double v) { return static_cast<double>(v); }
consteval double operator""_rad(unsigned long long v) { return static_cast<double>(v); }
// clang-format on

} // namespace plato::literals
