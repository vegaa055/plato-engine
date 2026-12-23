#include <plato/core/file.hpp>
#include <plato/core/profile.hpp>
#include <plato/texture/texture_file.hpp>

#include <cstring>
#include <limits>
#include <mutex>
#include <utility>

#include <basisu_transcoder.h>

namespace plato::texture {
namespace {

/// Sides that are plausible; what lies past them is damage.
constexpr u32 most_pixels = 16384;

void prepare_transcoder() {
    static std::once_flag once;
    std::call_once(once, [] { basist::basisu_transcoder_init(); });
}

Result<TextureFileInfo> open(basist::ktx2_transcoder& file, std::span<const std::byte> bytes) {
    prepare_transcoder();
    if (bytes.size() > std::numeric_limits<u32>::max() ||
        !file.init(bytes.data(), static_cast<u32>(bytes.size()))) {
        return fail(ErrorCode::InvalidData, "not a KTX2 file by Basis Universal, or a damaged one");
    }
    if (file.get_faces() != 1 || file.get_layers() > 1 || !file.is_ldr()) {
        return fail(ErrorCode::Unsupported, "a KTX2 file of cubes, layers or HDR: only single "
                                            "pictures are read");
    }
    TextureFileInfo info{
        .width = file.get_width(), .height = file.get_height(), .levels = file.get_levels()};
    if (info.width == 0 || info.height == 0 || info.width > most_pixels ||
        info.height > most_pixels || info.levels == 0) {
        return fail(ErrorCode::InvalidData, "a KTX2 file of {} x {} pixels in {} levels",
                    info.width, info.height, info.levels);
    }
    info.content = file.is_srgb() ? Content::Color : Content::Data;
    // (The library puts a zero after each value it reads.)
    if (const auto* value = file.find_key(content_entry); value != nullptr && value->size() >= 1) {
        const u8 content = (*value)[0];
        if (content > static_cast<u8>(Content::Data)) {
            return fail(ErrorCode::InvalidData, "a KTX2 file of an unknown content ({})", content);
        }
        info.content = static_cast<Content>(content);
    }
    if (const auto* value = file.find_key(key_entry);
        value != nullptr && value->size() >= sizeof(info.key)) {
        std::memcpy(&info.key, value->data(), sizeof(info.key));
    }
    return info;
}

/// Normals are kept as (x, x, x, y), which the encoder does best: BC5 takes them from there,
/// and other formats need y where BC5 has it.
void put_y_second(std::span<std::byte> pixels) {
    for (usize i = 0; i + 3 < pixels.size(); i += 4) {
        pixels[i + 1] = pixels[i + 3];
        pixels[i + 2] = std::byte{0};
        pixels[i + 3] = std::byte{255};
    }
}

} // namespace

Result<TextureFileInfo> read_texture_file_info(std::span<const std::byte> bytes) {
    basist::ktx2_transcoder file;
    return open(file, bytes);
}

Result<TextureData> decode_texture_file(std::span<const std::byte> bytes,
                                        const TextureSupport& support) {
    PLATO_PROFILE_ZONE("texture::decode_texture_file");
    basist::ktx2_transcoder file;
    const auto info = open(file, bytes);
    if (!info) {
        return std::unexpected(info.error());
    }
    if (!file.start_transcoding()) {
        return fail(ErrorCode::InvalidData, "the KTX2 file's data is damaged");
    }
    TextureData data{.content = info->content,
                     .width = info->width,
                     .height = info->height,
                     .levels = {},
                     .bytes = {}};
    auto target = basist::transcoder_texture_format::cTFRGBA32;
    if (support.block_compression) {
        const bool normal = info->content == Content::Normal;
        data.format = normal ? Format::Bc5 : Format::Bc7;
        target = normal ? basist::transcoder_texture_format::cTFBC5_RG
                        : basist::transcoder_texture_format::cTFBC7_RGBA;
    }
    usize size = 0;
    for (u32 l = 0; l < info->levels; ++l) {
        basist::ktx2_image_level_info from;
        if (!file.get_image_level_info(from, l, 0, 0)) {
            return fail(ErrorCode::InvalidData, "the KTX2 file's level {} is damaged", l);
        }
        const usize units =
            data.format == Format::Rgba8
                ? usize{from.m_orig_width} * from.m_orig_height * 4
                : usize{(from.m_orig_width + 3) / 4} * ((from.m_orig_height + 3) / 4) * 16;
        data.levels.push_back({.width = from.m_orig_width,
                               .height = from.m_orig_height,
                               .offset = size,
                               .size = units});
        size += (units + 15) / 16 * 16;
    }
    data.bytes.resize(size);
    for (u32 l = 0; l < info->levels; ++l) {
        const Level& level = data.levels[l];
        const usize unit = data.format == Format::Rgba8 ? 4 : 16;
        if (!file.transcode_image_level(l, 0, 0, data.bytes.data() + level.offset,
                                        static_cast<u32>(level.size / unit), target)) {
            return fail(ErrorCode::InvalidData, "the KTX2 file's level {} is damaged", l);
        }
        if (data.format == Format::Rgba8 && info->content == Content::Normal) {
            put_y_second(std::span(data.bytes).subspan(level.offset, level.size));
        }
    }
    return data;
}

Result<TextureData> read_texture_file(const std::filesystem::path& path,
                                      const TextureSupport& support) {
    auto bytes = files::read_bytes(path);
    if (!bytes) {
        return std::unexpected(std::move(bytes.error()));
    }
    auto data = decode_texture_file(*bytes, support);
    if (!data) {
        return fail(data.error().code, "{}: {}", path.string(), data.error().message);
    }
    return data;
}

} // namespace plato::texture
