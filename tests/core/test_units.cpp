#include <plato/core/units.hpp>

#include <doctest/doctest.h>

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
