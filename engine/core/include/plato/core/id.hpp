// Identifiers.
//
// NamedId<Tag>: a 64-bit hash of a readable name. Stable across runs and platforms,
//               and computable at compile time. The Tag keeps kinds of IDs apart.
// AssetId:      NamedId for assets ("body.earth"_id).
// Uuid:         a random 128-bit ID (RFC 9562 version 4) for things created at runtime
//               or in the editor that need a persistent identity (entities in a saved world).
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <array>
#include <compare>
#include <format>
#include <functional>
#include <string>
#include <string_view>

namespace plato {

/// 64-bit FNV-1a. Not cryptographic; asset cooking checks for collisions.
[[nodiscard]] constexpr u64 hash_fnv1a_64(std::string_view text) noexcept {
    u64 hash = 0xcbf29ce484222325ULL;
    for (const char ch : text) {
        hash ^= static_cast<u64>(static_cast<u8>(ch));
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

template <class Tag>
class NamedId {
public:
    constexpr NamedId() noexcept = default;
    constexpr explicit NamedId(std::string_view name) noexcept
        : value_(hash_fnv1a_64(name)) {}

    [[nodiscard]] static constexpr NamedId from_value(u64 value) noexcept {
        NamedId id;
        id.value_ = value;
        return id;
    }

    [[nodiscard]] constexpr u64 value() const noexcept { return value_; }
    [[nodiscard]] constexpr bool is_valid() const noexcept { return value_ != 0; }

    constexpr auto operator<=>(const NamedId&) const noexcept = default;

private:
    u64 value_ = 0;
};

struct AssetIdTag {};
using AssetId = NamedId<AssetIdTag>;

class Uuid {
public:
    using Bytes = std::array<u8, 16>;

    /// The nil UUID (all zeros).
    constexpr Uuid() noexcept = default;

    /// A new random (version 4) UUID. Uses a non-deterministic source: never call this
    /// from inside a simulation step, or runs stop being reproducible.
    [[nodiscard]] static Uuid generate();

    /// Parse the canonical 8-4-4-4-12 hex form (either case).
    [[nodiscard]] static Result<Uuid> parse(std::string_view text);

    [[nodiscard]] static constexpr Uuid from_bytes(const Bytes& bytes) noexcept {
        Uuid uuid;
        uuid.bytes_ = bytes;
        return uuid;
    }

    /// Lower-case canonical form, e.g. "0f8fad5b-d9cb-469f-a165-70867728950e".
    [[nodiscard]] std::string to_string() const;

    [[nodiscard]] constexpr const Bytes& bytes() const noexcept { return bytes_; }
    [[nodiscard]] constexpr bool is_nil() const noexcept { return bytes_ == Bytes{}; }

    constexpr auto operator<=>(const Uuid&) const noexcept = default;

private:
    Bytes bytes_{};
};

namespace literals {

consteval AssetId operator""_id(const char* text, std::size_t length) {
    return AssetId(std::string_view(text, length));
}

} // namespace literals
} // namespace plato

template <class Tag>
struct std::hash<plato::NamedId<Tag>> {
    std::size_t operator()(const plato::NamedId<Tag>& id) const noexcept {
        return id.value(); // already a well-mixed 64-bit hash
    }
};

template <>
struct std::hash<plato::Uuid> {
    std::size_t operator()(const plato::Uuid& uuid) const noexcept {
        plato::u64 result = 0;
        for (const plato::u8 byte : uuid.bytes()) {
            result = (result << 8U) ^ (result >> 56U) ^ static_cast<plato::u64>(byte);
        }
        return result;
    }
};

template <class Tag>
struct std::formatter<plato::NamedId<Tag>> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const plato::NamedId<Tag>& id, std::format_context& ctx) const {
        return std::format_to(ctx.out(), "{:#018x}", id.value());
    }
};

template <>
struct std::formatter<plato::Uuid> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const plato::Uuid& uuid, std::format_context& ctx) const {
        return std::format_to(ctx.out(), "{}", uuid.to_string());
    }
};
