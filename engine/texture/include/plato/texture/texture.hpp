// Textures as data: a definition naming a picture and saying what is in it.
//
//   assets/sandbox/textures/hull_color.texture.json
//   {
//     "$type": "plato.Texture@1",
//     "$id": "sandbox.textures.hull_color",
//     "source": "hull_color.png",
//     "content": "color"
//   }
//
// The cooker (plato::cook, the plato-cook tool) compresses the picture and its smaller copies
// (mips) into a .ktx2 file named after the asset; programs load that (texture_file.hpp).
// Materials name textures by asset (render::MaterialDef).
//
// What is in it decides how it is stored:
//   color    what is seen, sRGB: base colours, lights. Shaders get it linear.
//   normal   which way a surface faces, in tangent space, +y up (as glTF has it): x and y are
//            kept, more precisely than colours; shaders work out z
//   data     numbers, kept as they are: glTF's occlusion, roughness and metallic (r, g, b)
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <string>
#include <string_view>

namespace plato::reflect {
class TypeRegistry;
}

namespace plato::texture {

enum class Content : u8 { Color, Normal, Data };

/// plato.Texture@1.
struct TextureDef {
    /// A .png or .jpg file, relative to the definition's folder.
    std::string source;
    std::string content = "color"; ///< color, normal or data
    /// The largest side cooked, pixels: larger pictures are halved until they fit.
    u32 max_size = 4096;
    /// How hard the encoder tries: 0 (fast) to 4 (slow, a little better).
    u32 effort = 1;

    [[nodiscard]] Result<> validate() const;
};

/// What `content` names (validate() first).
[[nodiscard]] Result<Content> parse_content(std::string_view name);
[[nodiscard]] std::string_view to_string(Content content) noexcept;

/// Registers plato.Texture with reflect.
Result<> register_types(reflect::TypeRegistry& types);

} // namespace plato::texture
