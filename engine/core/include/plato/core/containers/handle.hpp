// Handle<Tag>: a typed, generational reference to an object owned elsewhere.
//
// A handle is an index into a slot plus the slot's generation at the time the handle
// was issued. When the object is removed, the slot's generation changes, so every old
// handle to it is detected as stale instead of silently pointing at whatever reuses the
// slot. Handles are 8 bytes, trivially copyable, and safe to store anywhere.
//
// The Tag type makes handles to different things incompatible:
//   Handle<Mesh> and Handle<Texture> cannot be mixed up.
//
// Handles are runtime references. Anything saved to disk is referenced by AssetId or
// Uuid instead.
#pragma once

#include <plato/core/types.hpp>

#include <compare>
#include <format>
#include <functional>

namespace plato {

template <class Tag>
class Handle {
public:
    /// The null handle. Generation 0 is never issued, so it never matches a live object.
    constexpr Handle() noexcept = default;
    constexpr Handle(u32 index, u32 generation) noexcept
        : index_(index)
        , generation_(generation) {}

    [[nodiscard]] constexpr u32 index() const noexcept { return index_; }
    [[nodiscard]] constexpr u32 generation() const noexcept { return generation_; }

    /// False for the null handle. A non-null handle may still be stale: ask its container.
    [[nodiscard]] constexpr bool is_null() const noexcept { return generation_ == 0; }
    constexpr explicit operator bool() const noexcept { return !is_null(); }

    /// Both fields packed into one integer (for hashing, debug display, C APIs).
    [[nodiscard]] constexpr u64 to_u64() const noexcept {
        return (static_cast<u64>(generation_) << 32U) | index_;
    }
    [[nodiscard]] static constexpr Handle from_u64(u64 packed) noexcept {
        return {static_cast<u32>(packed & 0xFFFF'FFFFU), static_cast<u32>(packed >> 32U)};
    }

    constexpr auto operator<=>(const Handle&) const noexcept = default;

private:
    u32 index_ = 0;
    u32 generation_ = 0;
};

} // namespace plato

template <class Tag>
struct std::hash<plato::Handle<Tag>> {
    std::size_t operator()(const plato::Handle<Tag>& handle) const noexcept {
        // splitmix64 finalizer: spreads index and generation over all bits.
        plato::u64 x = handle.to_u64();
        x = (x ^ (x >> 30U)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27U)) * 0x94d049bb133111ebULL;
        return x ^ (x >> 31U);
    }
};

template <class Tag>
struct std::formatter<plato::Handle<Tag>> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const plato::Handle<Tag>& handle, std::format_context& ctx) const {
        if (handle.is_null()) {
            return std::format_to(ctx.out(), "Handle(null)");
        }
        return std::format_to(ctx.out(), "Handle({}:{})", handle.index(), handle.generation());
    }
};
