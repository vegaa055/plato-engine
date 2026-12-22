#include <plato/astro/time_scales.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>

namespace plato::astro {
namespace {

using std::chrono::day;
using std::chrono::month;
using std::chrono::sys_days;
using std::chrono::year;
using std::chrono::year_month_day;

constexpr i64 seconds_a_day = 86'400;
constexpr f64 tt_minus_tai = 32.184;

/// Days from 1 January 2000.
constexpr i64 day_number(i32 y, u32 m, u32 d) noexcept {
    return (sys_days(year(y) / month(m) / day(d)) - sys_days(year(2000) / month(1) / day(1)))
        .count();
}

struct Leap {
    i64 from = 0;    ///< the first day it holds, from 1 January 2000
    i32 seconds = 0; ///< TAI - UTC from then on
};

/// IERS Bulletin C; the last is of 1 January 2017.
constexpr std::array leaps{
    Leap{day_number(1972, 1, 1), 10}, Leap{day_number(1972, 7, 1), 11},
    Leap{day_number(1973, 1, 1), 12}, Leap{day_number(1974, 1, 1), 13},
    Leap{day_number(1975, 1, 1), 14}, Leap{day_number(1976, 1, 1), 15},
    Leap{day_number(1977, 1, 1), 16}, Leap{day_number(1978, 1, 1), 17},
    Leap{day_number(1979, 1, 1), 18}, Leap{day_number(1980, 1, 1), 19},
    Leap{day_number(1981, 7, 1), 20}, Leap{day_number(1982, 7, 1), 21},
    Leap{day_number(1983, 7, 1), 22}, Leap{day_number(1985, 7, 1), 23},
    Leap{day_number(1988, 1, 1), 24}, Leap{day_number(1990, 1, 1), 25},
    Leap{day_number(1991, 1, 1), 26}, Leap{day_number(1992, 7, 1), 27},
    Leap{day_number(1993, 7, 1), 28}, Leap{day_number(1994, 7, 1), 29},
    Leap{day_number(1996, 1, 1), 30}, Leap{day_number(1997, 7, 1), 31},
    Leap{day_number(1999, 1, 1), 32}, Leap{day_number(2006, 1, 1), 33},
    Leap{day_number(2009, 1, 1), 34}, Leap{day_number(2012, 7, 1), 35},
    Leap{day_number(2015, 7, 1), 36}, Leap{day_number(2017, 1, 1), 37},
};

constexpr i32 leap_seconds(i64 on_day) noexcept {
    i32 seconds = leaps.front().seconds - 1;
    for (const Leap& leap : leaps) {
        if (on_day >= leap.from) {
            seconds = leap.seconds;
        }
    }
    return seconds;
}

/// The length of a day of UTC, s: one more if it ends in a leap second.
constexpr i64 day_length(i64 on_day) noexcept {
    // The step to 1972 is not a second anyone counted, only where the table starts.
    return on_day + 1 == leaps.front().from
               ? seconds_a_day
               : seconds_a_day + leap_seconds(on_day + 1) - leap_seconds(on_day);
}

/// TDB, from J2000, of a time of day in TT: both count from noon on 1 January 2000.
f64 tdb_of_tt(f64 tt) noexcept {
    // The ripple barely changes over its own size: one correction is exact to a double.
    return tt + tdb_minus_tt(tt + tdb_minus_tt(tt));
}

/// Two digits at `text[at]`, or nothing.
bool two_digits(std::string_view text, usize at, u32& value) {
    if (at + 2 > text.size() || text[at] < '0' || text[at] > '9' || text[at + 1] < '0' ||
        text[at + 1] > '9') {
        return false;
    }
    value = static_cast<u32>(text[at] - '0') * 10U + static_cast<u32>(text[at + 1] - '0');
    return true;
}

} // namespace

Result<> UtcDate::validate() const {
    if (year < 1600 || year > 2600) {
        return fail(ErrorCode::InvalidData, "year {}: from 1600 to 2600", year);
    }
    if (!(std::chrono::year(year) / std::chrono::month(month) / std::chrono::day(day)).ok()) {
        return fail(ErrorCode::InvalidData, "there is no day {:04}-{:02}-{:02}", year, month, day);
    }
    const bool last_minute = hour == 23 && minute == 59;
    const i64 extra = last_minute ? day_length(day_number(year, month, day)) - seconds_a_day : 0;
    if (hour > 23 || minute > 59 || !(second >= 0.0) || !(second < static_cast<f64>(60 + extra))) {
        return fail(ErrorCode::InvalidData, "there is no time {:02}:{:02}:{} on {:04}-{:02}-{:02}",
                    hour, minute, second, year, month, day);
    }
    return {};
}

Result<UtcDate> parse_utc(std::string_view text) {
    const std::string_view whole = text;
    const auto unreadable = [whole] {
        return fail(ErrorCode::InvalidData,
                    "'{}' is not a UTC date: write 2026-12-22 or 2026-12-22T18:30:00Z", whole);
    };
    if (text.ends_with('Z') || text.ends_with('z')) {
        text.remove_suffix(1);
    }
    UtcDate date{.hour = 0};
    u32 century = 0;
    u32 years = 0;
    if (!two_digits(text, 0, century) || !two_digits(text, 2, years) || text.size() < 10 ||
        text[4] != '-' || !two_digits(text, 5, date.month) || text[7] != '-' ||
        !two_digits(text, 8, date.day)) {
        return unreadable();
    }
    date.year = static_cast<i32>(century * 100U + years);
    text.remove_prefix(10);
    if (!text.empty()) {
        if ((text[0] != 'T' && text[0] != 't' && text[0] != ' ') ||
            !two_digits(text, 1, date.hour) || text.size() < 6 || text[3] != ':' ||
            !two_digits(text, 4, date.minute)) {
            return unreadable();
        }
        text.remove_prefix(6);
    }
    if (!text.empty()) {
        u32 seconds = 0;
        if (text[0] != ':' || !two_digits(text, 1, seconds)) {
            return unreadable();
        }
        text.remove_prefix(1);
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(),
                                                  date.second, std::chars_format::fixed);
        if (error != std::errc{} || end != text.data() + text.size()) {
            return unreadable();
        }
    }
    if (auto valid = date.validate(); !valid) {
        return std::unexpected(std::move(valid.error()));
    }
    return date;
}

std::string format_utc(const UtcDate& date, u32 decimals) {
    const u32 digits = std::min(decimals, 9U);
    const f64 scale = std::pow(10.0, digits);
    const f64 whole = std::floor(date.second);
    std::string text = std::format("{:04}-{:02}-{:02}T{:02}:{:02}:{:02}", date.year, date.month,
                                   date.day, date.hour, date.minute, static_cast<u32>(whole));
    if (digits > 0) {
        const f64 rest = std::min(std::floor((date.second - whole) * scale), scale - 1.0);
        text += std::format(".{:0{}}", static_cast<u64>(rest), digits);
    }
    return text + 'Z';
}

f64 leap_seconds_at(i32 year, u32 month, u32 day) noexcept {
    return static_cast<f64>(leap_seconds(day_number(year, month, day)));
}

f64 tdb_minus_tt(f64 tdb) noexcept {
    // The largest term, from the Earth's elliptic orbit: K sin E, with E its eccentric
    // anomaly (the constants of SPICE's leap second kernel, naif0012).
    const f64 mean_anomaly = 6.239996 + 1.99096871e-7 * tdb;
    return 1.657e-3 * std::sin(mean_anomaly + 1.671e-2 * std::sin(mean_anomaly));
}

f64 tdb_of(const UtcDate& date) noexcept {
    const i64 on_day = day_number(date.year, date.month, date.day);
    // Whole seconds are added as integers: only the fraction is ever rounded.
    const i64 whole = on_day * seconds_a_day - seconds_a_day / 2 + leap_seconds(on_day) +
                      static_cast<i64>(date.hour) * 3600 + static_cast<i64>(date.minute) * 60;
    return tdb_of_tt(static_cast<f64>(whole) + (date.second + tt_minus_tai));
}

UtcDate utc_of(f64 tdb) noexcept {
    const f64 tai = tdb - tdb_minus_tt(tdb) - tt_minus_tai;
    // The day: a guess that is at most one too late, for the leap seconds.
    const f64 from_midnight = tai + static_cast<f64>(seconds_a_day / 2);
    const auto starts = [](i64 on_day) {
        return static_cast<f64>(on_day * seconds_a_day + leap_seconds(on_day));
    };
    i64 on_day = static_cast<i64>(std::floor(from_midnight / static_cast<f64>(seconds_a_day)));
    while (from_midnight < starts(on_day)) {
        --on_day;
    }
    const f64 in_day = from_midnight - starts(on_day);
    const i64 whole =
        std::clamp<i64>(static_cast<i64>(std::floor(in_day)), 0, day_length(on_day) - 1);
    // A leap second belongs to the day's last minute: 23:59:60.
    const i64 minutes = std::min<i64>(whole / 60, 24 * 60 - 1);
    const year_month_day date(sys_days(year(2000) / month(1) / day(1)) +
                              std::chrono::days(static_cast<int>(on_day)));
    return {.year = static_cast<int>(date.year()),
            .month = static_cast<unsigned>(date.month()),
            .day = static_cast<unsigned>(date.day()),
            .hour = static_cast<u32>(minutes / 60),
            .minute = static_cast<u32>(minutes % 60),
            .second = in_day - static_cast<f64>(minutes * 60)};
}

f64 tdb_now() noexcept {
    // The system clock counts UTC days of 86400 s: turned into a date, the leap seconds
    // come out right.
    const auto now = std::chrono::system_clock::now();
    const auto midnight = std::chrono::floor<std::chrono::days>(now);
    const year_month_day date(midnight);
    const f64 seconds = std::chrono::duration<f64>(now - midnight).count();
    const u32 minutes = static_cast<u32>(seconds / 60.0);
    return tdb_of({.year = static_cast<int>(date.year()),
                   .month = static_cast<unsigned>(date.month()),
                   .day = static_cast<unsigned>(date.day()),
                   .hour = minutes / 60U,
                   .minute = minutes % 60U,
                   .second = seconds - 60.0 * minutes});
}

} // namespace plato::astro
