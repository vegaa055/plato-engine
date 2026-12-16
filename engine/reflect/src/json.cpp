#include <plato/core/assert.hpp>
#include <plato/reflect/json.hpp>
#include <plato/reflect/registry.hpp>

#include <charconv>
#include <format>
#include <optional>
#include <vector>

namespace plato::reflect {

namespace {

constexpr std::string_view type_key_name = "$type";

/// Files are for people: two-space indents, short arrays on one line.
struct PrettyOpts : glz::opts {
    char indentation_char = ' ';
    u8 indentation_width = 2;
    bool new_lines_in_arrays = false;
};

constexpr PrettyOpts pretty = [] {
    PrettyOpts opts{};
    opts.prettify = true;
    return opts;
}();

Result<TypeTag> document_type(const Json& document) {
    const auto* object = document.get_if<Json::object_t>();
    if (object == nullptr) {
        return fail(ErrorCode::InvalidData, "the document is not a JSON object");
    }
    const auto found = object->find(type_key_name);
    if (found == object->end()) {
        return fail(ErrorCode::InvalidData, "the document has no \"$type\"");
    }
    const auto* tag = found->second.get_if<std::string>();
    if (tag == nullptr) {
        return fail(ErrorCode::InvalidData, "\"$type\" is not a string");
    }
    return parse_type_tag(*tag);
}

// --- Scanning a JSON text already known to be valid ----------------------------------

bool is_space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

usize skip_space(std::string_view text, usize i) noexcept {
    while (i < text.size() && is_space(text[i])) {
        ++i;
    }
    return i;
}

/// From an opening quote to just past the closing one.
usize skip_string(std::string_view text, usize i) noexcept {
    for (++i; i < text.size() && text[i] != '"'; ++i) {
        if (text[i] == '\\') {
            ++i;
        }
    }
    return i + 1;
}

usize skip_value(std::string_view text, usize i) noexcept {
    if (i >= text.size()) {
        return i;
    }
    if (text[i] == '"') {
        return skip_string(text, i);
    }
    if (text[i] == '{' || text[i] == '[') {
        usize depth = 0;
        while (i < text.size()) {
            const char c = text[i];
            if (c == '"') {
                i = skip_string(text, i);
                continue;
            }
            ++i;
            if (c == '{' || c == '[') {
                ++depth;
            } else if ((c == '}' || c == ']') && --depth == 0) {
                break;
            }
        }
        return i;
    }
    while (i < text.size() && !is_space(text[i]) && text[i] != ',' && text[i] != '}' &&
           text[i] != ']') {
        ++i;
    }
    return i;
}

/// Whether a member name belongs to the file's header ("$type", "$id"...) rather than
/// to the type.
bool is_header_key(std::string_view key) noexcept {
    return key.starts_with('$');
}

/// The text with every top-level "$" member overwritten by spaces (commas fixed up), so
/// the rest reads as the type's own members at their original lines and columns. Empty
/// if the text is not laid out as expected (an escaped "$" key, for one).
std::optional<std::string> blank_header(std::string_view text) {
    struct Member {
        usize begin = 0; ///< the key's opening quote
        usize end = 0;   ///< just past the value
        usize comma = std::string_view::npos;
        bool header = false;
    };
    std::vector<Member> members;
    usize i = skip_space(text, 0);
    if (i >= text.size() || text[i] != '{') {
        return std::nullopt;
    }
    i = skip_space(text, i + 1);
    while (i < text.size() && text[i] == '"') {
        Member member;
        member.begin = i;
        const usize key_end = skip_string(text, i);
        member.header = key_end > i + 1 && text[i + 1] == '$';
        i = skip_space(text, key_end);
        if (i >= text.size() || text[i] != ':') {
            return std::nullopt;
        }
        member.end = skip_value(text, skip_space(text, i + 1));
        i = skip_space(text, member.end);
        const bool comma = i < text.size() && text[i] == ',';
        if (comma) {
            member.comma = i;
            i = skip_space(text, i + 1);
        }
        members.push_back(member);
        if (!comma) {
            break;
        }
    }
    if (i >= text.size() || text[i] != '}') {
        return std::nullopt;
    }
    std::string blanked(text);
    const auto blank = [&blanked](usize from, usize to) {
        for (usize c = from; c < to; ++c) {
            if (blanked[c] != '\n' && blanked[c] != '\r') {
                blanked[c] = ' ';
            }
        }
    };
    // Kept members keep the comma after them, except the last kept one.
    usize last_kept = members.size();
    for (usize m = 0; m < members.size(); ++m) {
        if (!members[m].header) {
            last_kept = m;
        }
    }
    for (usize m = 0; m < members.size(); ++m) {
        const Member& member = members[m];
        if (member.header) {
            blank(member.begin, member.end);
        }
        if (member.comma != std::string_view::npos && (member.header || m == last_kept)) {
            blank(member.comma, member.comma + 1);
        }
    }
    return blanked;
}

/// Removes every top-level "$" member.
void remove_header(Json& document) {
    auto* members = document.get_if<Json::object_t>();
    if (members == nullptr) {
        return;
    }
    std::vector<std::string> keys;
    for (const auto& [key, value] : *members) {
        if (is_header_key(key)) {
            keys.push_back(key);
        }
    }
    for (const std::string& key : keys) {
        members->erase(key);
    }
}

} // namespace

Result<TypeTag> parse_type_tag(std::string_view tag) {
    const usize at = tag.rfind('@');
    if (at == std::string_view::npos) {
        return fail(ErrorCode::InvalidData, "type tag '{}' has no '@version'", tag);
    }
    const std::string_view name = tag.substr(0, at);
    const std::string_view number = tag.substr(at + 1);
    u32 version = 0;
    const auto [end, error] =
        std::from_chars(number.data(), number.data() + number.size(), version);
    if (error != std::errc{} || end != number.data() + number.size() || version == 0) {
        return fail(ErrorCode::InvalidData, "type tag '{}': the version must be a number from 1",
                    tag);
    }
    if (!detail::valid_type_name(name)) {
        return fail(ErrorCode::InvalidData, "type tag '{}': invalid type name", tag);
    }
    return TypeTag{.name = std::string(name), .version = version};
}

Result<TypeTag> peek_json_type(std::string_view text) {
    Json document;
    if (const auto error = glz::read_json(document, text)) {
        return fail(ErrorCode::InvalidData, "not valid JSON: {}", glz::format_error(error, text));
    }
    return document_type(document);
}

Result<JsonHeader> peek_json_header(std::string_view text) {
    Json document;
    if (const auto error = glz::read_json(document, text)) {
        return fail(ErrorCode::InvalidData, "not valid JSON: {}", glz::format_error(error, text));
    }
    auto type = document_type(document);
    if (!type) {
        return std::unexpected(std::move(type.error()));
    }
    JsonHeader header{.type = std::move(*type), .strings = {}};
    for (const auto& [key, value] : document.get<Json::object_t>()) {
        if (is_header_key(key) && key != type_key_name) {
            if (const auto* string = value.get_if<std::string>()) {
                header.strings.emplace(key, *string);
            }
        }
    }
    return header;
}

Json* find_field(Json& object, std::string_view key) {
    auto* members = object.get_if<Json::object_t>();
    if (members == nullptr) {
        return nullptr;
    }
    const auto found = members->find(key);
    return found != members->end() ? &found->second : nullptr;
}

bool rename_field(Json& object, std::string_view from, std::string_view to) {
    auto* members = object.get_if<Json::object_t>();
    if (members == nullptr) {
        return false;
    }
    const auto found = members->find(from);
    if (found == members->end()) {
        return false;
    }
    Json value = std::move(found->second);
    members->erase(from);
    members->insert_or_assign(std::string(to), std::move(value));
    return true;
}

bool remove_field(Json& object, std::string_view key) {
    auto* members = object.get_if<Json::object_t>();
    return members != nullptr && members->erase(key) > 0;
}

void set_field(Json& object, std::string_view key, Json value) {
    if (auto* members = object.get_if<Json::object_t>()) {
        members->insert_or_assign(std::string(key), std::move(value));
    }
}

namespace detail {

Result<std::string> finish_json(const TypeInfo& info, std::string_view compact,
                                const HeaderStrings& header) {
    // Type names hold only letters, digits, '_' and '.', so the tag needs no escaping.
    std::string tagged = std::format("{{\"{}\":\"{}\"", type_key_name, info.type_tag());
    for (const auto& [key, text] : header) {
        PLATO_ASSERT(key.starts_with('$'), "header keys start with '$'");
        std::string quoted;
        if (glz::write_json(text, quoted)) {
            return fail(ErrorCode::InvalidData, "{}: could not write the header", info.name);
        }
        tagged += std::format(",\"{}\":{}", key, quoted);
    }
    if (compact.size() > 2) {
        tagged += ',';
        tagged += compact.substr(1);
    } else {
        tagged += '}';
    }
    Json document;
    if (const auto error = glz::read_json(document, tagged)) {
        return fail(ErrorCode::InvalidData, "{}: could not format JSON: {}", info.name,
                    glz::format_error(error, tagged));
    }
    std::string out;
    if (const auto error = glz::write<pretty>(document, out)) {
        return fail(ErrorCode::InvalidData, "{}: could not format JSON: {}", info.name,
                    glz::format_error(error));
    }
    out += '\n';
    return out;
}

Result<> migrate(const TypeInfo& info, Json& document, u32 from_version) {
    for (u32 version = from_version; version < info.version; ++version) {
        const MigrationFn migration =
            version - 1 < info.migrations.size() ? info.migrations[version - 1] : nullptr;
        if (migration == nullptr) {
            return fail(ErrorCode::Unsupported,
                        "{}: no migration from version {} to {} (files at version {} cannot "
                        "be read)",
                        info.name, version, version + 1, from_version);
        }
        if (auto upgraded = migration(document); !upgraded) {
            return fail(upgraded.error().code, "{}: migrating from version {}: {}", info.name,
                        version, upgraded.error().message);
        }
        if (!document.is_object()) {
            return fail(ErrorCode::InvalidData,
                        "{}: the migration from version {} did not leave an object", info.name,
                        version);
        }
    }
    return {};
}

Result<std::string> prepare_json(const TypeInfo& info, std::string_view text) {
    Json document;
    if (const auto error = glz::read_json(document, text)) {
        return fail(ErrorCode::InvalidData, "{}: not valid JSON: {}", info.name,
                    glz::format_error(error, text));
    }
    auto tag = document_type(document);
    if (!tag) {
        return fail(tag.error().code, "{}: {}", info.name, tag.error().message);
    }
    if (tag->name != info.name) {
        return fail(ErrorCode::InvalidData, "expected a {}, but the file holds a {}", info.name,
                    tag->name);
    }
    if (tag->version > info.version) {
        return fail(ErrorCode::Unsupported,
                    "{}: the file is at version {}, newer than this build reads ({})", info.name,
                    tag->version, info.version);
    }
    if (tag->version == info.version) {
        // Read the text as written, so errors point at the file's own lines.
        if (auto blanked = blank_header(text)) {
            return std::move(*blanked);
        }
    }
    remove_header(document);
    if (tag->version < info.version) {
        if (auto migrated = migrate(info, document, tag->version); !migrated) {
            return std::unexpected(std::move(migrated.error()));
        }
    }
    // Migrated (or with an escaped "$type" key): positions in errors are in this
    // rewritten document, not the file.
    std::string body;
    if (const auto error = glz::write_json(document, body)) {
        return fail(ErrorCode::InvalidData, "{}: {}", info.name, glz::format_error(error));
    }
    return body;
}

Result<std::optional<std::string>> upgrade_value(const TypeInfo& info, std::string_view text,
                                                 u32 version) {
    if (version == 0 || version > info.version) {
        return fail(ErrorCode::Unsupported, "{}: version {} (this build reads 1 to {})", info.name,
                    version, info.version);
    }
    if (version == info.version) {
        return std::optional<std::string>{};
    }
    Json document;
    if (const auto error = glz::read_json(document, text)) {
        return fail(ErrorCode::InvalidData, "{}: not valid JSON: {}", info.name,
                    glz::format_error(error, text));
    }
    if (auto migrated = migrate(info, document, version); !migrated) {
        return std::unexpected(std::move(migrated.error()));
    }
    std::string body;
    if (const auto error = glz::write_json(document, body)) {
        return fail(ErrorCode::InvalidData, "{}: {}", info.name, glz::format_error(error));
    }
    return std::optional<std::string>(std::move(body));
}

Error read_error(const TypeInfo& info, const glz::error_ctx& error, std::string_view buffer) {
    return Error{ErrorCode::InvalidData,
                 std::format("{}: {}", info.name, glz::format_error(error, buffer))};
}

} // namespace detail

} // namespace plato::reflect
