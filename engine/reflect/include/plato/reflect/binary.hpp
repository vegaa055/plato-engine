// Binary files: the cooked form of the same data, fast to load.
//
//   offset  size  field
//   0       4     magic "PLTB"
//   4       2     container version (1)
//   6       2     type name length, N
//   8       N     type name, UTF-8 ("sandbox.ShipDef")
//   8 + N   4     schema version
//   12 + N  ...   the value in BEVE (glaze's binary JSON: keys included, so members
//                 can be reordered without breaking files)
//
// Integers are little-endian. A file at the current schema version is read directly; an
// older one goes through JSON and the type's migrations, exactly like a JSON file.
#pragma once

#include <plato/reflect/json.hpp>

#include <bit>
#include <cstring>

#include <glaze/beve.hpp>

namespace plato::reflect {

static_assert(std::endian::native == std::endian::little,
              "the binary format is little-endian; add byte swaps for this target");

/// The type name and schema version in a binary file's header.
[[nodiscard]] Result<TypeTag> peek_binary_type(std::span<const std::byte> bytes);

namespace detail {

struct BinaryView {
    TypeTag tag;
    std::span<const std::byte> payload;
};

[[nodiscard]] std::vector<std::byte> binary_header(const TypeInfo& info);
[[nodiscard]] Result<BinaryView> parse_binary(std::span<const std::byte> bytes);
/// Checks the header against `info`. Returns true if the payload is at the current
/// version (read it directly); false if it is older (use upgrade_binary).
[[nodiscard]] Result<bool> check_binary(const TypeInfo& info, const BinaryView& view);
/// An older payload as compact JSON of the current version, migrated.
[[nodiscard]] Result<std::string> upgrade_binary(const TypeInfo& info, const BinaryView& view);

inline std::string_view as_chars(std::span<const std::byte> bytes) noexcept {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

} // namespace detail

template <class T>
[[nodiscard]] Result<std::vector<std::byte>> to_binary(const TypeInfo& info, const T& value) {
    std::string payload;
    if (const auto error = glz::write_beve(value, payload)) {
        return fail(ErrorCode::InvalidData, "{}: could not write binary: {}", info.name,
                    glz::format_error(error));
    }
    std::vector<std::byte> bytes = detail::binary_header(info);
    const usize header = bytes.size();
    bytes.resize(header + payload.size());
    std::memcpy(bytes.data() + header, payload.data(), payload.size());
    return bytes;
}

template <class T>
[[nodiscard]] Result<> from_binary(const TypeInfo& info, T& value,
                                   std::span<const std::byte> bytes) {
    auto view = detail::parse_binary(bytes);
    if (!view) {
        return std::unexpected(std::move(view.error()));
    }
    auto current = detail::check_binary(info, *view);
    if (!current) {
        return std::unexpected(std::move(current.error()));
    }
    if (*current) {
        const std::string_view payload = detail::as_chars(view->payload);
        if (const auto error = glz::read_beve(value, payload)) {
            return fail(ErrorCode::InvalidData, "{}: corrupt binary payload: {}", info.name,
                        glz::format_error(error));
        }
        return detail::validate(info, value);
    }
    auto body = detail::upgrade_binary(info, *view);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    if (const auto error = glz::read<detail::strict>(value, *body)) {
        return std::unexpected(detail::read_error(info, error, *body));
    }
    return detail::validate(info, value);
}

} // namespace plato::reflect
