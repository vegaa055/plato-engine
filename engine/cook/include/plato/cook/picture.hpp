// Pictures on the CPU: reading PNG and JPEG files, making smaller copies, and compressing
// them into cooked textures (texture/texture_file.hpp).
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/texture/texture.hpp>

#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

namespace plato::cook {

/// 8 bits a channel, the top row first.
struct Picture {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> rgba; ///< width * height * 4
};

/// Reads a .png or .jpg (told apart by what is in it). Without alpha it is opaque.
[[nodiscard]] Result<Picture> read_picture(std::span<const std::byte> bytes);
[[nodiscard]] Result<Picture> read_picture(const std::filesystem::path& path);

/// The picture at half its size (rounded down, at least 1): each pixel the mean of those it
/// covers. Colours are averaged as light, not as sRGB numbers, which would darken them; normals
/// as directions, and made unit length again.
[[nodiscard]] Picture half(const Picture& picture, texture::Content content);

/// The picture and each half of the one before, down to 1 x 1. Those larger than `max_size` are
/// left out.
[[nodiscard]] std::vector<Picture> mip_chain(Picture picture, texture::Content content,
                                             u32 max_size);

/// A cooked texture's file: `mips` compressed (UASTC, then Zstandard), `key` in it.
[[nodiscard]] Result<std::vector<std::byte>>
encode_texture(std::span<const Picture> mips, texture::Content content, u32 effort, u64 key);

} // namespace plato::cook
