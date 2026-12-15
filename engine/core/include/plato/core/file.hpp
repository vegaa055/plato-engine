// Whole-file reads and atomic whole-file writes.
//
// Writes go to "<path>.tmp" first and are then renamed over the target, so a crash
// mid-write never leaves a half-written asset or save file behind. Parent
// directories are not created automatically.
#pragma once

#include <plato/core/result.hpp>

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace plato::files {

[[nodiscard]] Result<std::string> read_text(const std::filesystem::path& path);
[[nodiscard]] Result<std::vector<std::byte>> read_bytes(const std::filesystem::path& path);

[[nodiscard]] Result<> write_text(const std::filesystem::path& path, std::string_view text);
[[nodiscard]] Result<> write_bytes(const std::filesystem::path& path,
                                   std::span<const std::byte> bytes);

} // namespace plato::files
