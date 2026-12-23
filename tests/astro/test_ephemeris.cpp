// The Sun, Moon and planets from JPL's ephemeris (ADR 0037): against eclipses that
// happened, known sizes, and themselves.
#include <plato/astro/ephemeris.hpp>
#include <plato/astro/time_scales.hpp>
#include <plato/core/celestial_axes.hpp>
#include <plato/core/units.hpp>
#include <plato/render/space.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <numbers>
#include <string>

using namespace plato;
using namespace plato::astro;

namespace {

constexpr f64 degrees = 180.0 / std::numbers::pi;

Ephemeris open_kernels() {
    auto ephemeris = Ephemeris::open(PLATO_KERNELS);
    REQUIRE_MESSAGE(ephemeris, (ephemeris ? std::string() : ephemeris.error().message));
    return std::move(*ephemeris);
}

f64 tdb(std::string_view text) {
    const auto date = parse_utc(text);
    REQUIRE(date);
    return tdb_of(*date);
}

struct Place {
    f64 latitude = 0.0;  ///< degrees, geocentric
    f64 longitude = 0.0; ///< degrees, east
    f64 off_axis = 0.0;  ///< how far the shadow's axis passes the Earth's centre, m
};

/// Where the axis of the Moon's shadow meets the ground.
Place shadow(const Ephemeris& ephemeris, f64 at) {
    const auto from_earth = [&](const char* body, f64 light_time) {
        const auto there = ephemeris.state(body, "solar system barycenter", at - light_time);
        const auto here = ephemeris.state("Earth", "solar system barycenter", at);
        REQUIRE(there);
        REQUIRE(here);
        return there->position - here->position;
    };
    const dvec3 moon = from_earth("Moon", 1.2);
    const dvec3 sun = from_earth("Sun", 499.0 * 1.01);
    const dvec3 along = glm::normalize(moon - sun);
    const f64 nearest = -glm::dot(moon, along); // from the Moon to the axis's closest point
    const dvec3 closest = moon + along * nearest;
    constexpr f64 radius = 6.371e6;
    const f64 off = glm::length(closest);
    if (off > radius) {
        return {.off_axis = off};
    }
    const dvec3 ground = closest - along * std::sqrt(radius * radius - off * off);
    const auto spin = ephemeris.spin("Earth", at);
    REQUIRE(spin);
    // Longitudes go from +x toward -z, as everywhere in the engine.
    const dvec3 fixed = glm::conjugate(spin->orientation) * ground / radius;
    return {.latitude = std::asin(fixed.y) * degrees,
            .longitude = std::atan2(-fixed.z, fixed.x) * degrees,
            .off_axis = off};
}

} // namespace

TEST_CASE("the Moon's shadow falls where eclipses were seen") {
    const Ephemeris ephemeris = open_kernels();
    // Greatest eclipse, by NASA's catalogue (UT; geographic latitudes, up to 0.2 degrees
    // from geocentric ones).
    struct Eclipse {
        const char* utc;
        f64 latitude;
        f64 longitude;
    };
    for (const auto& [utc, latitude, longitude] : {Eclipse{"2017-08-21T18:25:32Z", 37.0, -87.7},
                                                   Eclipse{"2024-04-08T18:17:16Z", 25.3, -104.1},
                                                   Eclipse{"1999-08-11T11:03:04Z", 45.1, 24.3},
                                                   Eclipse{"2026-08-12T17:45:51Z", 65.2, -25.2}}) {
        const Place place = shadow(ephemeris, tdb(utc));
        CAPTURE(utc);
        CAPTURE(place.off_axis);
        MESSAGE(utc, ": ", place.latitude, " N ", place.longitude, " E, not ", latitude, " N ",
                longitude, " E");
        CHECK(std::abs(place.latitude - latitude) < 0.4);
        CHECK(std::abs(place.longitude - longitude) * std::cos(latitude / degrees) < 0.4);
    }
    // A month earlier there was none.
    CHECK(shadow(ephemeris, tdb("2017-07-21T18:25:32Z")).off_axis > 1e7);
}

TEST_CASE("an eclipse leaves as much of the sun as was seen") {
    const Ephemeris ephemeris = open_kernels();
    // 21 August 2017: from Hopkinsville, Kentucky, total from 18:24:41 to 18:27:21; from New
    // York 71% covered at most, at 18:45.
    const auto uncovered = [&](const char* utc, f64 latitude, f64 longitude) {
        const f64 at = tdb(utc);
        const auto from_earth = [&](const char* body, f64 light_time) {
            const auto there = ephemeris.state(body, "solar system barycenter", at - light_time);
            const auto here = ephemeris.state("Earth", "solar system barycenter", at);
            REQUIRE(there);
            REQUIRE(here);
            return there->position - here->position;
        };
        const f64 up = latitude / degrees;
        const f64 east = longitude / degrees;
        const auto spin = ephemeris.spin("Earth", at);
        REQUIRE(spin);
        const dvec3 place =
            spin->orientation * (6.371e6 * dvec3(std::cos(up) * std::cos(east), std::sin(up),
                                                 -std::cos(up) * std::sin(east)));
        return render::sun_uncovered(
            place, {.position = from_earth("Sun", 499.0 * 1.01), .radius = 6.957e8},
            {.position = from_earth("Moon", 1.2), .radius = 1.7374e6});
    };
    CHECK(uncovered("2017-08-21T18:26:00Z", 36.8, -87.5) == 0.0);
    CHECK(uncovered("2017-08-21T18:22:00Z", 36.8, -87.5) > 0.0);
    CHECK(uncovered("2017-08-21T18:22:00Z", 36.8, -87.5) < 0.1);
    CHECK(uncovered("2017-08-21T18:30:00Z", 36.8, -87.5) > 0.0);
    CHECK(uncovered("2017-08-21T18:45:00Z", 40.6, -74.0) == doctest::Approx(0.29).epsilon(0.05));
    CHECK(uncovered("2017-08-21T15:00:00Z", 40.6, -74.0) == 1.0);
}

TEST_CASE("distances, masses and motions are the solar system's") {
    const Ephemeris ephemeris = open_kernels();
    const f64 at = tdb("2026-12-22T18:00:00Z");
    struct Known {
        const char* body;
        f64 nearest; ///< from the Sun, AU
        f64 farthest;
        f64 sun_masses; ///< the Sun's mass over the planet's (with its moons)
    };
    const auto sun_gm = ephemeris.gm("Sun");
    REQUIRE(sun_gm);
    CHECK(*sun_gm == doctest::Approx(1.32712440041e20).epsilon(1e-9));
    for (const auto& [body, nearest, farthest, sun_masses] :
         {Known{"Mercury", 0.307, 0.467, 6.0236e6}, Known{"Venus", 0.718, 0.729, 408523.7},
          Known{"Earth", 0.983, 1.017, 332946.0}, Known{"Mars", 1.381, 1.667, 3098703.6},
          Known{"Jupiter", 4.95, 5.46, 1047.3486}, Known{"Saturn", 9.0, 10.13, 3497.9},
          Known{"Uranus", 18.2, 20.1, 22902.98}, Known{"Neptune", 29.7, 30.4, 19412.24},
          Known{"Pluto", 29.6, 49.4, 1.36e8}}) {
        CAPTURE(body);
        const auto state = ephemeris.state(body, "Sun", at);
        REQUIRE(state);
        const f64 distance = glm::length(state->position) / 1.495978707e11;
        CHECK(distance > nearest);
        CHECK(distance < farthest);
        // All go round the same way, near the x-z plane, north being +y.
        const dvec3 pole = glm::normalize(glm::cross(state->position, state->velocity));
        CHECK(pole.y > std::cos(18.0 / degrees));
        const auto gm = ephemeris.gm(body);
        REQUIRE(gm);
        CHECK(*sun_gm / *gm == doctest::Approx(sun_masses).epsilon(0.01));
        // The velocity is the position's rate of change.
        const auto later = ephemeris.state(body, "Sun", at + 60.0);
        const auto earlier = ephemeris.state(body, "Sun", at - 60.0);
        REQUIRE(later);
        REQUIRE(earlier);
        const dvec3 rate = (later->position - earlier->position) / 120.0;
        CHECK(glm::length(rate - state->velocity) < 1e-3);
    }
}

TEST_CASE("the Earth turns once a sidereal day about its pole") {
    const Ephemeris ephemeris = open_kernels();
    const f64 at = tdb("2026-12-22T18:00:00Z");
    const auto spin = ephemeris.spin("Earth", at);
    REQUIRE(spin);
    CHECK(glm::length(spin->angular_velocity) == doctest::Approx(7.292115e-5).epsilon(1e-6));
    const dvec3 pole = spin->orientation * dvec3(0.0, 1.0, 0.0);
    CHECK(glm::length(glm::normalize(spin->angular_velocity) - pole) < 1e-6);
    // J2000's pole, but for 27 years of precession (0.15 degrees).
    CHECK(glm::dot(pole, from_equatorial(dvec3(0.0, 0.0, 1.0))) > std::cos(0.2 / degrees));
    // The orientation later is the one now, turned.
    const auto later = ephemeris.spin("Earth", at + 3600.0);
    REQUIRE(later);
    const f64 rate = glm::length(spin->angular_velocity);
    const dquat turned =
        glm::angleAxis(rate * 3600.0, spin->angular_velocity / rate) * spin->orientation;
    CHECK(std::abs(glm::dot(turned, later->orientation)) > 1.0 - 1e-12);
    // At noon in Greenwich, give or take the equation of time, the Sun is over its meridian.
    const f64 noon = tdb("2026-12-22T12:00:00Z");
    const auto sun = ephemeris.state("Sun", "Earth", noon);
    const auto at_noon = ephemeris.spin("Earth", noon);
    REQUIRE(sun);
    REQUIRE(at_noon);
    const dvec3 overhead = glm::conjugate(at_noon->orientation) * glm::normalize(sun->position);
    CHECK(std::abs(std::atan2(-overhead.z, overhead.x)) * degrees < 1.0);
    CHECK(std::asin(overhead.y) * degrees == doctest::Approx(-23.43).epsilon(0.005)); // solstice
}

TEST_CASE("what the ephemeris cannot say is an error, not an exit") {
    CHECK(!Ephemeris::open("no/such/folder"));
    const Ephemeris ephemeris = open_kernels();
    CHECK(!Ephemeris::open(PLATO_KERNELS)); // one at a time
    CHECK(!ephemeris.state("Vulcan", "Sun", 0.0));
    const auto late = ephemeris.state("Mars", "Sun", tdb("2200-01-01"));
    REQUIRE(!late);
    MESSAGE(late.error().message.substr(0, 160));
    CHECK(ephemeris.state("Mars", "Sun", 0.0)); // and it goes on working
    CHECK(!ephemeris.spin("Voyager 1", 0.0));
    CHECK(ephemeris.state("mars barycenter", "SUN", 0.0)->position ==
          ephemeris.state("Mars", "Sun", 0.0)->position);
}
