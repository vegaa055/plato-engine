// JSON files: one object per file, its type and schema version first.
//
//   {
//     "$type": "sandbox.ShipDef@1",
//     "mass": 1000,
//     "start_position": [0, -6, 0]
//   }
//
// Keys are the C++ member names. Vectors are [x, y, z], quaternions [w, x, y, z].
// Keys starting with "$" are the file's header, not the type's: "$type" is checked, and
// the others ("$id", which the asset system reads) are skipped.
//
// A type may check its values after every read (JSON, binary, migrated or not) with a
// member function `Result<> validate() const`; a failure is a read error.
// Reading is strict: an unknown key (a typo) is an error, with its line and column. A
// missing key keeps the member's default, so adding a member with a default needs no
// new version; renaming, removing or changing the meaning of one does, with a
// migration (registry.hpp).
//
// Usually reached through the registry:
//   auto ship = reflect::from_json<ShipDef>(registry, text);   // Result<ShipDef>
//   auto text = reflect::to_json(registry, ship);              // Result<std::string>
#pragma once

#include <plato/reflect/glm.hpp>
#include <plato/reflect/type_info.hpp>

#include <map>
#include <optional>
#include <utility>
#include <vector>

#include <glaze/json.hpp>

namespace plato::reflect {

/// A parsed "$type": name and schema version.
struct TypeTag {
    std::string name;
    u32 version = 0;

    friend bool operator==(const TypeTag&, const TypeTag&) = default;
};

/// "plato.Transform@3" -> {"plato.Transform", 3}.
[[nodiscard]] Result<TypeTag> parse_type_tag(std::string_view tag);
/// The "$type" of a JSON document, without reading the rest into a type.
[[nodiscard]] Result<TypeTag> peek_json_type(std::string_view text);

/// Header members to write after "$type": {{"$id", "sandbox.scene"}}. Keys start with '$'.
using HeaderStrings = std::vector<std::pair<std::string, std::string>>;

/// A document's header: its "$type", and its other "$" members that are strings.
struct JsonHeader {
    TypeTag type;
    std::map<std::string, std::string, std::less<>> strings; ///< "$id" -> "sandbox.ship"
};
[[nodiscard]] Result<JsonHeader> peek_json_header(std::string_view text);

// --- Helpers for migrations ----------------------------------------------------------

/// The member `key` of an object, or null if there is none (or it is not an object).
[[nodiscard]] Json* find_field(Json& object, std::string_view key);
/// Renames a member, keeping its value; returns false (changing nothing) if absent.
bool rename_field(Json& object, std::string_view from, std::string_view to);
/// Returns false if there was no such member.
bool remove_field(Json& object, std::string_view key);
/// Adds or replaces a member.
void set_field(Json& object, std::string_view key, Json value);

namespace detail {

/// Reading options: unknown keys are errors (glaze's default), and so is an array too
/// short for its fixed-size target ([1, 2] for a dvec3).
struct StrictOpts : glz::opts {
    bool error_on_missing_array_elements = true;
};
inline constexpr StrictOpts strict{};

/// Pretty-prints a compact JSON object with "$type" added as its first member, then
/// `header`'s members ("$id"), in order.
Result<std::string> finish_json(const TypeInfo& info, std::string_view compact,
                                const HeaderStrings& header = {});
/// Parses a document, checks its "$type" against `info`, removes its header, and runs
/// any migrations it needs. Returns the type's members as JSON: for a document at the
/// current version, the text itself with the "$" members blanked out (so read errors
/// give the file's lines and columns); otherwise the migrated document, compact.
Result<std::string> prepare_json(const TypeInfo& info, std::string_view text);
/// Runs migrations from `from_version` up to the current version.
Result<> migrate(const TypeInfo& info, Json& document, u32 from_version);
/// For read_value(): nothing if the value is at the current version (read the text as
/// it is), or the value migrated from `version`, as compact JSON.
Result<std::optional<std::string>> upgrade_value(const TypeInfo& info, std::string_view text,
                                                 u32 version);
/// A read error, with the position and a snippet of `buffer`.
Error read_error(const TypeInfo& info, const glz::error_ctx& error, std::string_view buffer);

template <class T>
concept validated = requires(const T& value) {
    { value.validate() } -> std::same_as<Result<>>;
};

/// Runs T::validate(), if T has one, naming the type in a failure.
template <class T>
[[nodiscard]] Result<> validate(const TypeInfo& info, const T& value) {
    if constexpr (validated<T>) {
        if (auto valid = value.validate(); !valid) {
            return fail(valid.error().code, "{}: {}", info.name, valid.error().message);
        }
    }
    return {};
}

} // namespace detail

/// The value as a document: pretty JSON with "$type" first, then `header` ("$id").
template <class T>
[[nodiscard]] Result<std::string> to_json(const TypeInfo& info, const T& value,
                                          const HeaderStrings& header = {}) {
    std::string compact;
    if (const auto error = glz::write_json(value, compact)) {
        return fail(ErrorCode::InvalidData, "{}: could not write JSON: {}", info.name,
                    glz::format_error(error));
    }
    return detail::finish_json(info, compact, header);
}

/// Reads into `value`; members the file leaves out keep their current values. On
/// failure `value` may be partly read.
template <class T>
[[nodiscard]] Result<> from_json(const TypeInfo& info, T& value, std::string_view text) {
    auto body = detail::prepare_json(info, text);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    if (const auto error = glz::read<detail::strict>(value, *body)) {
        return std::unexpected(detail::read_error(info, error, *body));
    }
    return detail::validate(info, value);
}

// --- Values inside other documents ---------------------------------------------------
//
// A world file holds many components, each a JSON value with no header of its own; the
// file records each type's schema version once. These read and write such values.

/// The value as compact JSON, with no header.
template <class T>
[[nodiscard]] Result<std::string> write_value(const TypeInfo& info, const T& value) {
    std::string out;
    if (const auto error = glz::write_json(value, out)) {
        return fail(ErrorCode::InvalidData, "{}: could not write JSON: {}", info.name,
                    glz::format_error(error));
    }
    return out;
}

/// Reads a value written at schema `version` of the type (older versions are migrated
/// first). As strict as from_json(), and validated.
template <class T>
[[nodiscard]] Result<> read_value(const TypeInfo& info, T& value, std::string_view text,
                                  u32 version) {
    auto upgraded = detail::upgrade_value(info, text, version);
    if (!upgraded) {
        return std::unexpected(std::move(upgraded.error()));
    }
    const std::string_view body = *upgraded ? std::string_view(**upgraded) : text;
    if (const auto error = glz::read<detail::strict>(value, body)) {
        return std::unexpected(detail::read_error(info, error, body));
    }
    return detail::validate(info, value);
}

} // namespace plato::reflect
