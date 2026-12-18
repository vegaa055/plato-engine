#include "screenshot.hpp"

#include <array>
#include <fstream>
#include <string_view>
#include <system_error>
#include <vector>

namespace sandbox {
namespace {

/// CRC-32 (ISO 3309), as PNG chunks carry.
std::array<u32, 256> make_crc_table() {
    std::array<u32, 256> table{};
    for (u32 n = 0; n < 256; ++n) {
        u32 c = n;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1U) != 0 ? 0xEDB88320U ^ (c >> 1U) : c >> 1U;
        }
        table[n] = c;
    }
    return table;
}

u32 crc32(std::span<const u8> bytes, u32 crc = 0) {
    static const std::array<u32, 256> table = make_crc_table();
    crc = ~crc;
    for (const u8 byte : bytes) {
        crc = table[(crc ^ byte) & 0xFFU] ^ (crc >> 8U);
    }
    return ~crc;
}

void put_u32(std::vector<u8>& out, u32 value) {
    out.push_back(static_cast<u8>(value >> 24U));
    out.push_back(static_cast<u8>(value >> 16U));
    out.push_back(static_cast<u8>(value >> 8U));
    out.push_back(static_cast<u8>(value));
}

/// A chunk: length, type, data, and the CRC of type and data.
void put_chunk(std::vector<u8>& out, std::string_view type, std::span<const u8> data) {
    put_u32(out, static_cast<u32>(data.size()));
    const usize start = out.size();
    out.insert(out.end(), type.begin(), type.end());
    out.insert(out.end(), data.begin(), data.end());
    put_u32(out, crc32(std::span(out).subspan(start)));
}

} // namespace

Result<> write_png(const std::filesystem::path& path, u32 width, u32 height,
                   std::span<const u8> rgba) {
    const usize row = usize{width} * 4;
    if (width == 0 || height == 0 || rgba.size() != row * height) {
        return fail(ErrorCode::InvalidArgument, "{}x{} pixels need {} bytes, not {}", width, height,
                    row * height, rgba.size());
    }
    // The image data: each row starts with filter type 0 (none).
    std::vector<u8> raw;
    raw.reserve((row + 1) * height);
    for (u32 y = 0; y < height; ++y) {
        raw.push_back(0);
        const auto line = rgba.subspan(y * row, row);
        raw.insert(raw.end(), line.begin(), line.end());
    }
    // A zlib stream of stored (uncompressed) deflate blocks, then the Adler-32 of `raw`.
    std::vector<u8> zlib = {0x78, 0x01};
    constexpr usize block = 65535;
    for (usize at = 0; at < raw.size(); at += block) {
        const usize length = std::min(block, raw.size() - at);
        zlib.push_back(at + length == raw.size() ? 1 : 0); // final block?
        zlib.push_back(static_cast<u8>(length));
        zlib.push_back(static_cast<u8>(length >> 8U));
        zlib.push_back(static_cast<u8>(~length));
        zlib.push_back(static_cast<u8>(~length >> 8U));
        zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(at),
                    raw.begin() + static_cast<std::ptrdiff_t>(at + length));
    }
    u32 a = 1;
    u32 b = 0;
    for (const u8 byte : raw) {
        a = (a + byte) % 65521U;
        b = (b + a) % 65521U;
    }
    put_u32(zlib, (b << 16U) | a);

    std::vector<u8> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<u8> header;
    put_u32(header, width);
    put_u32(header, height);
    header.insert(header.end(), {8, 6, 0, 0, 0}); // 8 bits, RGBA, deflate, no filter, no interlace
    put_chunk(png, "IHDR", header);
    put_chunk(png, "IDAT", zlib);
    put_chunk(png, "IEND", {});

    std::error_code error;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), error);
    }
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        return fail(ErrorCode::IoError, "cannot write {}", path.string());
    }
    file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    if (!file) {
        return fail(ErrorCode::IoError, "writing {} failed", path.string());
    }
    return {};
}

} // namespace sandbox
