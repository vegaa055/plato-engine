// Fixed-width type aliases used throughout the engine.
#pragma once

#include <cstddef>
#include <cstdint>

namespace plato {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

using i8 = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;

using f32 = float;
using f64 = double;

using usize = std::size_t;
using isize = std::ptrdiff_t;

static_assert(sizeof(f32) == 4, "f32 must be IEEE-754 single precision");
static_assert(sizeof(f64) == 8, "f64 must be IEEE-754 double precision");
static_assert(sizeof(usize) == 8, "Plato Engine targets 64-bit platforms only");

} // namespace plato
