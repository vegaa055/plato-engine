// Screenshots: the renderer's captured frames, written as PNG files.
//
// The PNG is uncompressed (deflate's stored blocks), so a 1080p shot is about 8 MB: no
// compression library needed, and any viewer opens it.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <filesystem>
#include <span>

namespace sandbox {

using namespace plato;

/// Write `width` x `height` 8-bit RGBA pixels (rows top to bottom) to `path` as a PNG,
/// making its folder if need be.
Result<> write_png(const std::filesystem::path& path, u32 width, u32 height,
                   std::span<const u8> rgba);

} // namespace sandbox
