// JSON files: one object per file, its type and schema version first.
//
//   {
//     "$type": "sandbox.ShipDef@1",
//     "mass": 1000,
//     "start_position": [0, -6, 0]
//   }
//
// Keys are the C++ member names. Vectors are [x, y, z], quaternions [w, x, y, z].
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

/// Pretty-prints a compact JSON object with "$type" added as its first member.
Result<std::string> finish_json(const TypeInfo& info, std::string_view compact);
/// Parses a document, checks its "$type" against `info`, removes it, and runs any
/// migrations it needs. Returns the type's members as JSON: for a document at the
/// current version, the text itself with "$type" blanked out (so read errors give the
/// file's lines and columns); otherwise the migrated document, compact.
Result<std::string> prepare_json(const TypeInfo& info, std::string_view text);
/// Runs migrations from `from_version` up to the current version.
Result<> migrate(const TypeInfo& info, Json& document, u32 from_version);
/// A read error, with the position and a snippet of `buffer`.
Error read_error(const TypeInfo& info, const glz::error_ctx& error, std::string_view buffer);

} // namespace detail

template <class T>
[[nodiscard]] Result<std::string> to_json(const TypeInfo& info, const T& value) {
    std::string compact;
    if (const auto error = glz::write_json(value, compact)) {
        return fail(ErrorCode::InvalidData, "{}: could not write JSON: {}", info.name,
                    glz::format_error(error));
    }
    return detail::finish_json(info, compact);
}

/// Reads into `value`; members the file leaves out keep their current values.
template <class T>
[[nodiscard]] Result<> from_json(const TypeInfo& info, T& value, std::string_view text) {
    auto body = detail::prepare_json(info, text);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    if (const auto error = glz::read<detail::strict>(value, *body)) {
        return std::unexpected(detail::read_error(info, error, *body));
    }
    return {};
}

} // namespace plato::reflect
