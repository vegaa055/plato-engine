// Dates and the time scales behind them (ADR 0037).
//
// The simulation counts seconds that are all alike. Clocks on the wall do not: they show
// UTC, into which 27 leap seconds have been put since 1972 to keep step with the Earth.
// Four scales, each a step from the next:
//
//   UTC   what people write down.
//   TAI   atomic clocks: UTC plus the leap seconds so far (37 s since 2017).
//   TT    TAI + 32.184 s: what a clock on the Earth's surface would show.
//   TDB   what the planets' ephemerides are written in, and the simulation runs in: TT, but
//         for a ripple of 1.7 ms a year from the Earth's motion round the Sun.
//
// A moment is held as TDB seconds from J2000 (noon on 1 January 2000), called `tdb` here.
// A double is good to about 0.1 microseconds there.
//
// UTC before 1972 ran at other rates, and before 1960 there was none; as NASA's SPICE does,
// such dates are taken to be 9 s behind TAI. After the last leap second known, none is
// expected.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <string>
#include <string_view>

namespace plato::astro {

/// A date and a time of day, in UTC, in the Gregorian calendar.
struct UtcDate {
    i32 year = 2000;
    u32 month = 1;    ///< 1-12
    u32 day = 1;      ///< 1-31
    u32 hour = 12;    ///< 0-23
    u32 minute = 0;   ///< 0-59
    f64 second = 0.0; ///< 0 to below 60, or 61 in a minute that ends in a leap second

    /// A day that exists, a time that exists on it; years 1600 to 2600.
    [[nodiscard]] Result<> validate() const;
    bool operator==(const UtcDate&) const = default;
};

/// Reads "2026-12-22", "2026-12-22T18:30" or "2026-12-22T18:30:05.25", with a space for the
/// T and a Z at the end if you like. Nothing else: no other zones, no month names.
[[nodiscard]] Result<UtcDate> parse_utc(std::string_view text);
/// "2026-12-22T18:30:05Z", with `decimals` (0-9) digits after the second, cut off, not
/// rounded: a clock shows the second it is in.
[[nodiscard]] std::string format_utc(const UtcDate& date, u32 decimals = 0);

/// TAI - UTC, s, on a day at 0 h.
[[nodiscard]] f64 leap_seconds_at(i32 year, u32 month, u32 day) noexcept;
/// TDB - TT, s: the yearly ripple, to about 30 microseconds.
[[nodiscard]] f64 tdb_minus_tt(f64 tdb) noexcept;

/// The date must be valid (validate()).
[[nodiscard]] f64 tdb_of(const UtcDate& date) noexcept;
[[nodiscard]] UtcDate utc_of(f64 tdb) noexcept;
/// This moment, by the computer's clock.
[[nodiscard]] f64 tdb_now() noexcept;

} // namespace plato::astro
