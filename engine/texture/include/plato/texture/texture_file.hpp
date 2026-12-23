// Cooked textures: KTX2 files, made ready for a GPU.
//
//   auto data = texture::read_texture_file(path, {.block_compression = true});
//   data->format          // Bc7, Bc5, or Rgba8 for a GPU without those
//   data->levels[0]       // the whole picture; each level after it half as large
//
// The file holds UASTC blocks, which no desktop GPU reads, but which become BC7 or BC5 blocks
// faster than a picture could be compressed. So one file serves every GPU. (Any KTX2 file by
// Basis Universal will do; ones of ours also say what they were cooked from.)
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/texture/texture.hpp>

#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

namespace plato::texture {

enum class Format : u8 {
    Rgba8, ///< 4 bytes a pixel
    Bc5,   ///< x and y (normals): 16 bytes for 4x4 pixels
    Bc7,   ///< rgba: 16 bytes for 4x4 pixels
};

/// The picture at one size.
struct Level {
    u32 width = 0;
    u32 height = 0;
    usize offset = 0; ///< in TextureData::bytes; a multiple of 16
    usize size = 0;   ///< bytes
};

struct TextureData {
    Format format = Format::Rgba8;
    Content content = Content::Color;
    u32 width = 0;
    u32 height = 0;
    std::vector<Level> levels; ///< the largest first
    std::vector<std::byte> bytes;

    /// Whether shaders must turn it from sRGB to linear (samplers do).
    [[nodiscard]] bool srgb() const noexcept { return content == Content::Color; }
};

/// What a file says without its pictures being read.
struct TextureFileInfo {
    u64 key = 0; ///< a hash of what it was cooked from (cook::cook_key); 0: not one of ours
    Content content = Content::Color;
    u32 width = 0;
    u32 height = 0;
    u32 levels = 0;
};

/// What the GPU can read.
struct TextureSupport {
    bool block_compression = true; ///< BC5 and BC7
};

[[nodiscard]] Result<TextureFileInfo> read_texture_file_info(std::span<const std::byte> bytes);

/// Every level, in the best format there is for it. Fails, saying why, for damaged files and
/// for ones that are not single pictures.
[[nodiscard]] Result<TextureData> decode_texture_file(std::span<const std::byte> bytes,
                                                      const TextureSupport& support);
/// decode_texture_file() of the file at `path`.
[[nodiscard]] Result<TextureData> read_texture_file(const std::filesystem::path& path,
                                                    const TextureSupport& support);

/// The keys of what our cooker adds to a file's key/value data.
inline constexpr const char* key_entry = "platoKey";         ///< u64, little-endian
inline constexpr const char* content_entry = "platoContent"; ///< a Content, one byte

} // namespace plato::texture
