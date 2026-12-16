#include <plato/reflect/binary.hpp>
#include <plato/reflect/registry.hpp>

#include <array>

#include <glaze/beve/beve_to_json.hpp>

namespace plato::reflect {

namespace {

constexpr std::array<std::byte, 4> magic{std::byte{'P'}, std::byte{'L'}, std::byte{'T'},
                                         std::byte{'B'}};
constexpr u16 container_version = 1;
constexpr usize fixed_header = 4 + 2 + 2 + 4; // magic, container, name length, version

template <class T>
void append(std::vector<std::byte>& bytes, T value) {
    const usize at = bytes.size();
    bytes.resize(at + sizeof(T));
    std::memcpy(bytes.data() + at, &value, sizeof(T));
}

template <class T>
T load(const std::byte* at) {
    T value{};
    std::memcpy(&value, at, sizeof(T));
    return value;
}

} // namespace

Result<TypeTag> peek_binary_type(std::span<const std::byte> bytes) {
    auto view = detail::parse_binary(bytes);
    if (!view) {
        return std::unexpected(std::move(view.error()));
    }
    return view->tag;
}

namespace detail {

std::vector<std::byte> binary_header(const TypeInfo& info) {
    std::vector<std::byte> bytes(magic.begin(), magic.end());
    append(bytes, container_version);
    append(bytes, static_cast<u16>(info.name.size()));
    const usize at = bytes.size();
    bytes.resize(at + info.name.size());
    std::memcpy(bytes.data() + at, info.name.data(), info.name.size());
    append(bytes, info.version);
    return bytes;
}

Result<BinaryView> parse_binary(std::span<const std::byte> bytes) {
    if (bytes.size() < fixed_header || !std::equal(magic.begin(), magic.end(), bytes.begin())) {
        return fail(ErrorCode::InvalidData, "not a Plato binary file (no PLTB header)");
    }
    if (const auto container = load<u16>(bytes.data() + 4); container != container_version) {
        return fail(ErrorCode::Unsupported, "binary container version {} (this build reads {})",
                    container, container_version);
    }
    const usize name_size = load<u16>(bytes.data() + 6);
    if (bytes.size() < fixed_header + name_size) {
        return fail(ErrorCode::InvalidData, "truncated binary header");
    }
    BinaryView view;
    view.tag.name = std::string(as_chars(bytes.subspan(8, name_size)));
    view.tag.version = load<u32>(bytes.data() + 8 + name_size);
    view.payload = bytes.subspan(fixed_header + name_size);
    if (!valid_type_name(view.tag.name) || view.tag.version == 0) {
        return fail(ErrorCode::InvalidData, "corrupt binary header (type '{}', version {})",
                    view.tag.name, view.tag.version);
    }
    return view;
}

Result<bool> check_binary(const TypeInfo& info, const BinaryView& view) {
    if (view.tag.name != info.name) {
        return fail(ErrorCode::InvalidData, "expected a {}, but the file holds a {}", info.name,
                    view.tag.name);
    }
    if (view.tag.version > info.version) {
        return fail(ErrorCode::Unsupported,
                    "{}: the file is at version {}, newer than this build reads ({})", info.name,
                    view.tag.version, info.version);
    }
    return view.tag.version == info.version;
}

Result<std::string> upgrade_binary(const TypeInfo& info, const BinaryView& view) {
    std::string text;
    if (const auto error = glz::beve_to_json(as_chars(view.payload), text)) {
        return fail(ErrorCode::InvalidData, "{}: corrupt binary payload: {}", info.name,
                    glz::format_error(error));
    }
    Json document;
    if (const auto error = glz::read_json(document, text)) {
        return fail(ErrorCode::InvalidData, "{}: corrupt binary payload: {}", info.name,
                    glz::format_error(error, text));
    }
    if (auto migrated = migrate(info, document, view.tag.version); !migrated) {
        return std::unexpected(std::move(migrated.error()));
    }
    std::string body;
    if (const auto error = glz::write_json(document, body)) {
        return fail(ErrorCode::InvalidData, "{}: {}", info.name, glz::format_error(error));
    }
    return body;
}

} // namespace detail

} // namespace plato::reflect
