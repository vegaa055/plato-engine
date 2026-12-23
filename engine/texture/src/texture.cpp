#include <plato/reflect/registry.hpp>
#include <plato/texture/texture.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <utility>

namespace plato::texture {

Result<Content> parse_content(std::string_view name) {
    for (const Content content : {Content::Color, Content::Normal, Content::Data}) {
        if (name == to_string(content)) {
            return content;
        }
    }
    return fail(ErrorCode::InvalidData, "unknown content '{}' (color, normal or data)", name);
}

std::string_view to_string(Content content) noexcept {
    switch (content) {
    case Content::Color: return "color";
    case Content::Normal: return "normal";
    case Content::Data: return "data";
    }
    return "?";
}

Result<> TextureDef::validate() const {
    const std::filesystem::path path(source);
    if (source.empty()) {
        return fail(ErrorCode::InvalidData, "a texture needs a source picture");
    }
    if (path.is_absolute() || path.has_root_path()) {
        return fail(ErrorCode::InvalidData, "source '{}' must be relative to the definition",
                    source);
    }
    std::string extension = path.extension().string();
    std::ranges::transform(extension, extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (extension != ".png" && extension != ".jpg" && extension != ".jpeg") {
        return fail(ErrorCode::InvalidData, "source '{}' is not a .png or .jpg", source);
    }
    if (auto parsed = parse_content(content); !parsed) {
        return std::unexpected(std::move(parsed.error()));
    }
    if (max_size < 4 || max_size > 16384) {
        return fail(ErrorCode::InvalidData, "max_size must be 4 to 16384, not {}", max_size);
    }
    if (effort > 4) {
        return fail(ErrorCode::InvalidData, "effort must be 0 to 4, not {}", effort);
    }
    return {};
}

Result<> register_types(reflect::TypeRegistry& types) {
    if (auto added = types.add<TextureDef>("plato.Texture"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    return {};
}

} // namespace plato::texture
