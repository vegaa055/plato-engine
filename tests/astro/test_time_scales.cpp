// Dates and time scales (ADR 0037), against known moments and NASA's own conversion.
#include <plato/astro/time_scales.hpp>
#include <plato/core/random.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string>

#include <SpiceUsr.h>

using namespace plato;
using namespace plato::astro;

namespace {

f64 tdb(std::string_view text) {
    const auto date = parse_utc(text);
    REQUIRE_MESSAGE(date, text);
    return tdb_of(*date);
}

} // namespace

TEST_CASE("J2000 is noon TT on 1 January 2000") {
    // TT was 64.184 s ahead of UTC: 32 leap seconds and 32.184 s.
    CHECK(std::abs(tdb("2000-01-01T11:58:55.816Z")) < 1e-4);
    CHECK(leap_seconds_at(1999, 12, 31) == 32.0);
    CHECK(leap_seconds_at(2016, 12, 31) == 36.0);
    CHECK(leap_seconds_at(2026, 12, 22) == 37.0);
    CHECK(leap_seconds_at(1965, 1, 1) == 9.0);
}

TEST_CASE("a leap second is a second like any other") {
    const f64 before = tdb("2016-12-31T23:59:59Z");
    const f64 leap = tdb("2016-12-31T23:59:60Z");
    const f64 after = tdb("2017-01-01T00:00:00Z");
    CHECK(leap - before == doctest::Approx(1.0).epsilon(1e-6));
    CHECK(after - leap == doctest::Approx(1.0).epsilon(1e-6));
    CHECK(format_utc(utc_of(leap + 0.25), 2) == "2016-12-31T23:59:60.25Z");
    CHECK(format_utc(utc_of(after + 0.25)) == "2017-01-01T00:00:00Z");
    CHECK(!parse_utc("2015-12-31T23:59:60Z")); // that day had none
    CHECK(!parse_utc("2016-12-31T22:59:60Z"));
}

TEST_CASE("dates read and written") {
    CHECK(parse_utc("2026-12-22") == UtcDate{.year = 2026, .month = 12, .day = 22, .hour = 0});
    CHECK(parse_utc("2026-12-22 18:30") ==
          UtcDate{.year = 2026, .month = 12, .day = 22, .hour = 18, .minute = 30});
    CHECK(parse_utc("1999-02-28T01:02:03.5z") ==
          UtcDate{.year = 1999, .month = 2, .day = 28, .hour = 1, .minute = 2, .second = 3.5});
    for (const char* bad : {"", "now", "2026", "2026-13-01", "2026-02-29", "26-12-22",
                            "2026-12-22T", "2026-12-22T18", "2026-12-22T24:00", "2026-12-22T18:60",
                            "2026-12-22T18:30:", "2026-12-22T18:30:61", "2026-12-22T18:30:05+01:00",
                            "2026-12-22T18:30:5", "2026-12-22T18:30:05x", "1066-10-14"}) {
        CAPTURE(bad);
        CHECK(!parse_utc(bad));
    }
    CHECK(format_utc({.year = 2026, .month = 1, .day = 2, .hour = 3, .minute = 4, .second = 5.999},
                     2) == "2026-01-02T03:04:05.99Z");
}

TEST_CASE("UTC to TDB and back, over three centuries") {
    Pcg32 random(37);
    f64 worst = 0.0;
    for (u32 i = 0; i < 20000; ++i) {
        const f64 at = random.uniform(-4.7e9, 4.7e9); // 1851 to 2148
        const UtcDate date = utc_of(at);
        REQUIRE(date.validate());
        worst = std::max(worst, std::abs(tdb_of(date) - at));
    }
    CHECK(worst < 3e-6); // a double's step at 1850 is 1e-6
    const f64 now = tdb_now();
    CHECK(now > tdb("2026-01-01"));
    CHECK(now < tdb("2200-01-01"));
}

TEST_CASE("the same as SPICE's conversion") {
    std::array<SpiceChar, 7> action{"RETURN"};
    std::array<SpiceChar, 5> nothing{"NONE"};
    erract_c("SET", 0, action.data());
    errprt_c("SET", 0, nothing.data());
    ldpool_c(PLATO_DOWNLOADS "/naif0012.tls");
    REQUIRE(failed_c() == SPICEFALSE);
    Pcg32 random(38);
    f64 worst = 0.0;
    const auto compare = [&worst](const UtcDate& date) {
        std::string text = format_utc(date, 6);
        text.pop_back(); // SPICE takes no Z
        SpiceDouble et = 0.0;
        str2et_c(text.c_str(), &et);
        REQUIRE_MESSAGE(failed_c() == SPICEFALSE, text);
        CAPTURE(text);
        const f64 off = std::abs(tdb(text) - et);
        CHECK(off < 2e-6);
        worst = std::max(worst, off);
    };
    for (u32 i = 0; i < 4000; ++i) {
        compare(utc_of(random.uniform(-4.7e9, 4.7e9)));
    }
    // Either side of every change of the leap seconds, and in it.
    for (i32 year = 1972; year <= 2018; ++year) {
        for (const auto& [month, day] : {std::pair{12U, 31U}, std::pair{6U, 30U}}) {
            for (const f64 second : {59.0, 60.0}) {
                const UtcDate date{.year = year,
                                   .month = month,
                                   .day = day,
                                   .hour = 23,
                                   .minute = 59,
                                   .second = second};
                if (date.validate()) {
                    compare(date);
                }
            }
            const u32 next = month == 12U ? 1U : 7U;
            compare({.year = month == 12U ? year + 1 : year, .month = next, .day = 1, .hour = 0});
        }
    }
    clpool_c();
    reset_c();
    MESSAGE("off by at most ", worst, " s");
}
