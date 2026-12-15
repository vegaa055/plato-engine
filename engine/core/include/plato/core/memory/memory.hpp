// Low-level memory helpers: alignment arithmetic and byte-size literals.
#pragma once

#include <plato/core/types.hpp>

#include <bit>
#include <cstdint>

namespace plato {

/// Size used to keep data written by different threads on separate cache lines.
/// (std::hardware_destructive_interference_size is avoided: GCC warns that its
/// value can differ between compiler flags, which makes it unsafe in headers.)
inline constexpr usize cache_line_size = 64;

[[nodiscard]] constexpr bool is_power_of_two(usize value) noexcept {
    return std::has_single_bit(value);
}

/// Round `value` up to a multiple of `alignment`, which must be a power of two.
[[nodiscard]] constexpr usize align_up(usize value, usize alignment) noexcept {
    return (value + alignment - 1) & ~(alignment - 1);
}

[[nodiscard]] inline bool is_aligned(const void* pointer, usize alignment) noexcept {
    return (reinterpret_cast<std::uintptr_t>(pointer) & (alignment - 1)) == 0;
}

namespace literals {

// usize{v}, not static_cast: on Windows usize *is* unsigned long long, and GCC's
// -Wuseless-cast would reject the cast there.
consteval usize operator""_KiB(unsigned long long v) {
    return usize{v} * 1024U;
}
consteval usize operator""_MiB(unsigned long long v) {
    return usize{v} * 1024U * 1024U;
}
consteval usize operator""_GiB(unsigned long long v) {
    return usize{v} * 1024U * 1024U * 1024U;
}

} // namespace literals
} // namespace plato
