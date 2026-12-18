#include <plato/core/units.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>

using namespace plato::literals;
namespace constants = plato::constants;

// Literals are consteval: these are checked by the compiler, not at run time.
static_assert(1.0_km == 1000.0);
static_assert(1_AU == constants::astronomical_unit);
static_assert(1_day == 86'400.0);

TEST_CASE("length literals convert to metres") {
    CHECK(2.5_mm == doctest::Approx(0.0025));
    CHECK(42_m == 42.0);
    CHECK(3_km == 3000.0);
    CHECK(1.5_AU == 1.5 * 149'597'870'700.0);
    CHECK(6.371_Mm == doctest::Approx(6'371'000.0));
    CHECK(149.6_Gm == doctest::Approx(0.99999_AU).epsilon(1e-4));
}

TEST_CASE("the Earth's spin and the Moon's orbit") {
    // A sidereal day is one turn at the Earth's rotation rate.
    CHECK(constants::earth_rotation_rate * constants::sidereal_day ==
          doctest::Approx(2.0 * std::numbers::pi).epsilon(1e-6));
    // Kepler's third law with GM of the Earth and Moon gives the sidereal month (27.32 d).
    const double a = constants::moon_semi_major_axis;
    const double period =
        2.0 * std::numbers::pi * std::sqrt(a * a * a / (constants::gm_earth + constants::gm_moon));
    CHECK(period / constants::day == doctest::Approx(27.32).epsilon(0.002));
}

TEST_CASE("time literals convert to seconds") {
    CHECK(90_min == 5400.0);
    CHECK(2_h == 7200.0);
    CHECK(1_yr == 365.25 * 86'400.0);
}

TEST_CASE("mass, speed and angle literals") {
    CHECK(500_g == doctest::Approx(0.5));
    CHECK(2_tonne == 2000.0);
    CHECK(7.8_kmps == doctest::Approx(7800.0));
    CHECK(180_deg == doctest::Approx(std::numbers::pi));
    CHECK(90.0_deg == doctest::Approx(std::numbers::pi / 2.0));
}

TEST_CASE("derived astronomical constants") {
    // Exact by definition: c * Julian year.
    CHECK(constants::light_year == 9'460'730'472'580'800.0);
    CHECK(constants::parsec == doctest::Approx(3.0856775814913673e16));
    CHECK(1_pc == constants::parsec);
}
