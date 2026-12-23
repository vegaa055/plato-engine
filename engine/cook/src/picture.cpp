#include <plato/cook/picture.hpp>
#include <plato/core/file.hpp>
#include <plato/core/math.hpp>
#include <plato/core/profile.hpp>
#include <plato/texture/texture_file.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

#include <basisu_comp.h>

namespace plato::cook {
namespace {

constexpr u32 most_pixels = 16384;

void prepare_encoder() {
    static std::once_flag once;
    std::call_once(once, [] { basisu::basisu_encoder_init(); });
}

f32 to_linear(u8 value) {
    static const std::array<f32, 256> table = [] {
        std::array<f32, 256> made{};
        for (usize i = 0; i < made.size(); ++i) {
            const f32 s = static_cast<f32>(i) / 255.0F;
            made[i] = s <= 0.04045F ? s / 12.92F : std::pow((s + 0.055F) / 1.055F, 2.4F);
        }
        return made;
    }();
    return table[value];
}

u8 to_byte(f32 value) {
    return static_cast<u8>(std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
}

u8 to_srgb(f32 l) {
    return to_byte(l <= 0.0031308F ? l * 12.92F : 1.055F * std::pow(l, 1.0F / 2.4F) - 0.055F);
}

/// A pixel as numbers that can be averaged, and back.
vec4 open_pixel(const u8* p, texture::Content content) {
    const vec4 plain(static_cast<f32>(p[0]) / 255.0F, static_cast<f32>(p[1]) / 255.0F,
                     static_cast<f32>(p[2]) / 255.0F, static_cast<f32>(p[3]) / 255.0F);
    switch (content) {
    case texture::Content::Color:
        return {to_linear(p[0]), to_linear(p[1]), to_linear(p[2]), plain.w};
    case texture::Content::Normal: return {vec3(plain) * 2.0F - 1.0F, plain.w};
    case texture::Content::Data: break;
    }
    return plain;
}

void close_pixel(vec4 value, texture::Content content, u8* p) {
    p[3] = to_byte(value.w);
    if (content == texture::Content::Color) {
        p[0] = to_srgb(value.x);
        p[1] = to_srgb(value.y);
        p[2] = to_srgb(value.z);
        return;
    }
    if (content == texture::Content::Normal) {
        const vec3 mean(value);
        const f32 length = glm::length(mean);
        value =
            vec4((length > 1e-6F ? mean / length : vec3(0.0F, 0.0F, 1.0F)) * 0.5F + 0.5F, value.w);
    }
    p[0] = to_byte(value.x);
    p[1] = to_byte(value.y);
    p[2] = to_byte(value.z);
}

/// Which pixels of `from` a pixel of `to` covers, in one direction: with an odd size, three,
/// the outer two in part.
struct Cover {
    u32 first = 0;
    u32 count = 0;
    std::array<f32, 4> share{};
};
Cover cover_of(u32 at, u32 from, u32 to) {
    const f32 scale = static_cast<f32>(from) / static_cast<f32>(to);
    const f32 low = static_cast<f32>(at) * scale;
    const f32 high = low + scale;
    Cover cover{.first = static_cast<u32>(low), .count = 0, .share = {}};
    for (u32 i = cover.first; i < from && cover.count < 4; ++i) {
        const f32 part =
            std::min(high, static_cast<f32>(i + 1)) - std::max(low, static_cast<f32>(i));
        if (part <= 1e-4F) {
            break;
        }
        cover.share[cover.count++] = part / scale;
    }
    return cover;
}

} // namespace

Result<Picture> read_picture(std::span<const std::byte> bytes) {
    prepare_encoder();
    const auto* data = reinterpret_cast<const u8*>(bytes.data());
    constexpr std::array<u8, 4> png = {0x89, 'P', 'N', 'G'};
    constexpr std::array<u8, 2> jpeg = {0xFF, 0xD8};
    basisu::image image;
    bool read = false;
    if (bytes.size() >= png.size() && std::memcmp(data, png.data(), png.size()) == 0) {
        read = basisu::load_png(data, bytes.size(), image);
    } else if (bytes.size() >= jpeg.size() && std::memcmp(data, jpeg.data(), jpeg.size()) == 0) {
        read = basisu::load_jpg(data, bytes.size(), image);
    } else {
        return fail(ErrorCode::InvalidData, "neither a PNG nor a JPEG file");
    }
    if (!read || image.get_width() == 0 || image.get_height() == 0) {
        return fail(ErrorCode::InvalidData, "a damaged picture");
    }
    if (image.get_width() > most_pixels || image.get_height() > most_pixels) {
        return fail(ErrorCode::InvalidData, "{} x {} pixels: at most {} a side are read",
                    image.get_width(), image.get_height(), most_pixels);
    }
    Picture picture{.width = image.get_width(), .height = image.get_height(), .rgba = {}};
    picture.rgba.resize(usize{picture.width} * picture.height * 4);
    for (u32 y = 0; y < picture.height; ++y) {
        for (u32 x = 0; x < picture.width; ++x) {
            const basisu::color_rgba& from = image(x, y);
            u8* to = picture.rgba.data() + (usize{y} * picture.width + x) * 4;
            to[0] = from.r;
            to[1] = from.g;
            to[2] = from.b;
            to[3] = from.a;
        }
    }
    return picture;
}

Result<Picture> read_picture(const std::filesystem::path& path) {
    auto bytes = files::read_bytes(path);
    if (!bytes) {
        return std::unexpected(std::move(bytes.error()));
    }
    auto picture = read_picture(*bytes);
    if (!picture) {
        return fail(picture.error().code, "{}: {}", path.string(), picture.error().message);
    }
    return picture;
}

Picture half(const Picture& picture, texture::Content content) {
    Picture out{.width = std::max(picture.width / 2, 1U),
                .height = std::max(picture.height / 2, 1U),
                .rgba = {}};
    out.rgba.resize(usize{out.width} * out.height * 4);
    std::vector<Cover> across(out.width);
    for (u32 x = 0; x < out.width; ++x) {
        across[x] = cover_of(x, picture.width, out.width);
    }
    for (u32 y = 0; y < out.height; ++y) {
        const Cover down = cover_of(y, picture.height, out.height);
        for (u32 x = 0; x < out.width; ++x) {
            vec4 sum(0.0F);
            for (u32 j = 0; j < down.count; ++j) {
                const u8* row = picture.rgba.data() + usize{down.first + j} * picture.width * 4;
                for (u32 i = 0; i < across[x].count; ++i) {
                    sum += open_pixel(row + usize{across[x].first + i} * 4, content) *
                           (down.share[j] * across[x].share[i]);
                }
            }
            close_pixel(sum, content, out.rgba.data() + (usize{y} * out.width + x) * 4);
        }
    }
    return out;
}

std::vector<Picture> mip_chain(Picture picture, texture::Content content, u32 max_size) {
    PLATO_PROFILE_ZONE("cook::mip_chain");
    while (std::max(picture.width, picture.height) > max_size) {
        picture = half(picture, content);
    }
    std::vector<Picture> mips;
    mips.push_back(std::move(picture));
    while (mips.back().width > 1 || mips.back().height > 1) {
        mips.push_back(half(mips.back(), content));
    }
    return mips;
}

Result<std::vector<std::byte>> encode_texture(std::span<const Picture> mips,
                                              texture::Content content, u32 effort, u64 key) {
    PLATO_PROFILE_ZONE("cook::encode_texture");
    if (mips.empty() || mips.front().rgba.empty()) {
        return fail(ErrorCode::InvalidArgument, "no picture to encode");
    }
    prepare_encoder();
    basisu::basis_compressor_params params;
    params.set_format_mode(basist::basis_tex_format::cUASTC_LDR_4x4);
    params.set_srgb_options(content == texture::Content::Color);
    constexpr std::array<u32, 5> levels = {
        basisu::cPackUASTCLevelFastest, basisu::cPackUASTCLevelFaster,
        basisu::cPackUASTCLevelDefault, basisu::cPackUASTCLevelSlower,
        basisu::cPackUASTCLevelVerySlow};
    params.m_pack_uastc_ldr_4x4_flags = levels[std::min<usize>(effort, levels.size() - 1)];
    params.m_create_ktx2_file = true;
    params.m_ktx2_uastc_supercompression = basist::KTX2_SS_ZSTANDARD;
    params.m_ktx2_zstd_supercompression_level = 12;
    params.m_status_output = false;
    params.m_write_output_basis_or_ktx2_files = false;

    const auto to_image = [&](const Picture& picture) {
        basisu::image image(picture.width, picture.height);
        for (u32 y = 0; y < picture.height; ++y) {
            for (u32 x = 0; x < picture.width; ++x) {
                const u8* p = picture.rgba.data() + (usize{y} * picture.width + x) * 4;
                // Normals as (x, x, x, y): its blocks keep alpha apart from the rest, so the two
                // do not disturb each other.
                image(x, y) = content == texture::Content::Normal
                                  ? basisu::color_rgba(p[0], p[0], p[0], p[1])
                                  : basisu::color_rgba(p[0], p[1], p[2], p[3]);
            }
        }
        return image;
    };
    params.m_source_images.push_back(to_image(mips.front()));
    if (mips.size() > 1) {
        basisu::vector<basisu::image> smaller;
        for (const Picture& mip : mips.subspan(1)) {
            smaller.push_back(to_image(mip));
        }
        params.m_source_mipmap_images.push_back(smaller);
    }
    const auto add_value = [&](const char* name, std::span<const std::byte> value) {
        basist::key_value entry;
        for (const char* c = name; *c != '\0'; ++c) {
            entry.m_key.push_back(static_cast<u8>(*c));
        }
        entry.m_key.push_back(0);
        for (const std::byte b : value) {
            entry.m_value.push_back(static_cast<u8>(b));
        }
        params.m_key_values.push_back(entry);
    };
    const auto kind = static_cast<std::byte>(content);
    add_value(texture::content_entry, std::span(&kind, 1));
    add_value(texture::key_entry, std::as_bytes(std::span(&key, 1)));

    basisu::job_pool threads(std::clamp(std::thread::hardware_concurrency(), 1U, 16U));
    params.m_pJob_pool = &threads;
    params.m_multithreading = true;

    basisu::basis_compressor compressor;
    if (!compressor.init(params)) {
        return fail(ErrorCode::Unknown, "Basis Universal did not take the picture");
    }
    if (const auto result = compressor.process(); result != basisu::basis_compressor::cECSuccess) {
        return fail(ErrorCode::Unknown, "Basis Universal could not encode the picture ({})",
                    static_cast<int>(result));
    }
    const basisu::uint8_vec& file = compressor.get_output_ktx2_file();
    std::vector<std::byte> out(file.size());
    std::memcpy(out.data(), file.data(), out.size());
    return out;
}

} // namespace plato::cook
