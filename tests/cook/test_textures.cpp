// Textures from pictures to what a GPU reads, and meshes that move from glTF files.
#include <plato/cook/cook.hpp>
#include <plato/cook/gltf_import.hpp>
#include <plato/cook/picture.hpp>
#include <plato/core/file.hpp>
#include <plato/core/id.hpp>
#include <plato/core/random.hpp>
#include <plato/geometry/skeleton.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/texture/texture_file.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <vector>

using namespace plato;
using cook::Picture;
using texture::Content;
using texture::TextureDef;
namespace fs = std::filesystem;

namespace {

class TempDir {
public:
    TempDir()
        : path_(fs::temp_directory_path() / ("plato_test_" + Uuid::generate().to_string())) {
        fs::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    [[nodiscard]] const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

/// A .png that is not compressed: 8 bits, RGBA.
std::vector<std::byte> png(const Picture& picture) {
    std::vector<u8> out{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    const auto big = [](std::vector<u8>& to, u32 v) {
        for (const u32 shift : {24U, 16U, 8U, 0U}) {
            to.push_back(static_cast<u8>(v >> shift));
        }
    };
    const auto chunk = [&](const char* type, const std::vector<u8>& data) {
        big(out, static_cast<u32>(data.size()));
        const usize from = out.size();
        out.insert(out.end(), type, type + 4);
        out.insert(out.end(), data.begin(), data.end());
        u32 crc = 0xFFFFFFFFU;
        for (usize i = from; i < out.size(); ++i) {
            crc ^= out[i];
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc >> 1) ^ ((crc & 1U) != 0 ? 0xEDB88320U : 0U);
            }
        }
        big(out, ~crc);
    };
    std::vector<u8> header;
    big(header, picture.width);
    big(header, picture.height);
    header.insert(header.end(), {8, 6, 0, 0, 0});
    chunk("IHDR", header);
    std::vector<u8> rows;
    const usize stride = usize{picture.width} * 4;
    for (u32 y = 0; y < picture.height; ++y) {
        rows.push_back(0);
        const auto row = picture.rgba.begin() + static_cast<std::ptrdiff_t>(y * stride);
        rows.insert(rows.end(), row, row + static_cast<std::ptrdiff_t>(stride));
    }
    std::vector<u8> packed{0x78, 0x01};
    for (usize at = 0; at < rows.size(); at += 65535) {
        const usize size = std::min<usize>(rows.size() - at, 65535);
        packed.push_back(at + size == rows.size() ? 1 : 0);
        for (const usize v : {size, ~size}) {
            packed.push_back(static_cast<u8>(v & 0xFFU));
            packed.push_back(static_cast<u8>((v >> 8) & 0xFFU));
        }
        const auto from = rows.begin() + static_cast<std::ptrdiff_t>(at);
        packed.insert(packed.end(), from, from + static_cast<std::ptrdiff_t>(size));
    }
    u32 a = 1;
    u32 b = 0;
    for (const u8 v : rows) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    big(packed, (b << 16) | a);
    chunk("IDAT", packed);
    chunk("IEND", {});
    const auto bytes = std::as_bytes(std::span(out));
    return {bytes.begin(), bytes.end()};
}

/// Smooth colours, or the normals of gentle hills.
Picture painted(u32 width, u32 height, Content content) {
    Picture picture{.width = width, .height = height, .rgba = {}};
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            const f32 u = static_cast<f32>(x) / static_cast<f32>(width) * 6.28F;
            const f32 v = static_cast<f32>(y) / static_cast<f32>(height) * 6.28F;
            vec3 c(0.5F + 0.4F * std::sin(u), 0.5F + 0.4F * std::cos(v * 2.0F),
                   0.5F + 0.3F * std::sin(u + v));
            if (content == Content::Normal) {
                c = glm::normalize(vec3(0.5F * std::sin(u), 0.5F * std::cos(v), 1.0F)) * 0.5F +
                    0.5F;
            }
            for (int i = 0; i < 3; ++i) {
                picture.rgba.push_back(static_cast<u8>(std::lround(c[i] * 255.0F)));
            }
            picture.rgba.push_back(255);
        }
    }
    return picture;
}

/// The mean difference between a picture and a decoded level, of the channels given.
f64 mean_error(const Picture& picture, const texture::TextureData& data, usize level,
               int channels) {
    const auto* pixels = reinterpret_cast<const u8*>(data.bytes.data()) + data.levels[level].offset;
    f64 sum = 0.0;
    for (usize i = 0; i < picture.rgba.size(); i += 4) {
        for (usize c = 0; c < static_cast<usize>(channels); ++c) {
            sum += std::abs(int{pixels[i + c]} - int{picture.rgba[i + c]});
        }
    }
    return sum / (static_cast<f64>(picture.rgba.size() / 4) * channels);
}

} // namespace

TEST_CASE("pictures are read from PNG and JPEG files") {
    const Picture picture = painted(37, 21, Content::Color);
    const auto read = cook::read_picture(png(picture));
    REQUIRE_MESSAGE(read, (read ? "" : read.error().message));
    CHECK(read->width == 37);
    CHECK(read->height == 21);
    CHECK(read->rgba == picture.rgba);
    const auto photo = cook::read_picture(fs::path(PLATO_ASSET_ROOT) / "sandbox" / "models" /
                                          "explorer" / "explorer_metal_surface.jpg");
    REQUIRE_MESSAGE(photo, (photo ? "" : photo.error().message));
    CHECK(photo->width == 1024);
    CHECK(photo->rgba.size() == 1024 * 1024 * 4);
    CHECK(photo->rgba[3] == 255);

    std::vector<std::byte> cut = png(picture);
    cut.resize(cut.size() / 2);
    CHECK(!cook::read_picture(cut));
    CHECK(!cook::read_picture(std::vector<std::byte>(100, std::byte{7})));
    CHECK(!cook::read_picture(std::vector<std::byte>{}));
    CHECK(!cook::read_picture(fs::path("nowhere.png")));
}

TEST_CASE("smaller copies: light is averaged, not its sRGB numbers; normals stay unit length") {
    const Picture checks{
        .width = 2,
        .height = 2,
        .rgba = {0, 0, 0, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 255}};
    CHECK(cook::half(checks, Content::Color).rgba == std::vector<u8>{188, 188, 188, 255});
    const Picture data = cook::half(checks, Content::Data);
    CHECK(data.width == 1);
    CHECK(data.height == 1);
    CHECK(std::abs(int{data.rgba[0]} - 128) <= 1);
    // One leans left, one right: together they face straight on.
    const Picture leaning{.width = 2, .height = 1, .rgba = {218, 128, 218, 255, 37, 128, 218, 255}};
    const Picture straight = cook::half(leaning, Content::Normal);
    CHECK(std::abs(int{straight.rgba[0]} - 128) <= 1);
    CHECK(straight.rgba[2] >= 254);

    // Odd sizes lose nothing: the mean stays.
    Picture odd{.width = 5, .height = 3, .rgba = std::vector<u8>(60, 0)};
    for (usize i = 0; i < 15; ++i) {
        odd.rgba[i * 4] = i % 5 == 4 ? 250 : 0; // the last column
    }
    const Picture halved = cook::half(odd, Content::Data);
    CHECK(halved.width == 2);
    CHECK(halved.height == 1);
    CHECK(std::abs((halved.rgba[0] + halved.rgba[4]) / 2 - 50) <= 1);

    const auto mips = cook::mip_chain(painted(40, 12, Content::Color), Content::Color, 4096);
    REQUIRE(mips.size() == 6); // 40, 20, 10, 5, 2, 1
    CHECK(mips[3].width == 5);
    CHECK(mips[3].height == 1);
    CHECK(mips.back().width == 1);
    const auto fewer = cook::mip_chain(painted(40, 12, Content::Color), Content::Color, 16);
    REQUIRE(fewer.size() == 4);
    CHECK(fewer[0].width == 10);
}

TEST_CASE("cooked textures come back nearly as they were, in the format the GPU has") {
    for (const Content content : {Content::Color, Content::Normal, Content::Data}) {
        CAPTURE(to_string(content));
        const auto mips = cook::mip_chain(painted(100, 60, content), content, 4096);
        const auto file = cook::encode_texture(mips, content, TextureDef{}.effort, 77);
        REQUIRE_MESSAGE(file, (file ? "" : file.error().message));
        const auto info = texture::read_texture_file_info(*file);
        REQUIRE_MESSAGE(info, (info ? "" : info.error().message));
        CHECK(info->key == 77);
        CHECK(info->content == content);
        CHECK(info->width == 100);
        CHECK(info->height == 60);
        CHECK(info->levels == mips.size());

        const auto plain = texture::decode_texture_file(*file, {.block_compression = false});
        REQUIRE_MESSAGE(plain, (plain ? "" : plain.error().message));
        CHECK(plain->format == texture::Format::Rgba8);
        CHECK(plain->srgb() == (content == Content::Color));
        REQUIRE(plain->levels.size() == mips.size());
        for (usize l = 0; l < mips.size(); ++l) {
            CAPTURE(l);
            CHECK(plain->levels[l].width == mips[l].width);
            CHECK(plain->levels[l].height == mips[l].height);
            CHECK(plain->levels[l].size == mips[l].rgba.size());
            // The smallest have as many colours in a block as others in the whole picture.
            const f64 error = mean_error(mips[l], *plain, l, content == Content::Normal ? 2 : 3);
            CHECK(error < (l == 0 ? 1.5 : 16.0));
        }

        const auto blocks = texture::decode_texture_file(*file, {.block_compression = true});
        REQUIRE_MESSAGE(blocks, (blocks ? "" : blocks.error().message));
        CHECK(blocks->format ==
              (content == Content::Normal ? texture::Format::Bc5 : texture::Format::Bc7));
        REQUIRE(blocks->levels.size() == mips.size());
        for (const texture::Level& level : blocks->levels) {
            CHECK(level.offset % 16 == 0);
            CHECK(level.size == usize{(level.width + 3) / 4} * ((level.height + 3) / 4) * 16);
            CHECK(level.offset + level.size <= blocks->bytes.size());
        }
    }
}

TEST_CASE("damaged textures are refused, never trusted") {
    const auto mips = cook::mip_chain(painted(64, 64, Content::Color), Content::Color, 4096);
    const auto good = cook::encode_texture(mips, Content::Color, 0, 1);
    REQUIRE(good);
    const texture::TextureSupport support{};
    for (usize size = 0; size < good->size(); size += 131) {
        CHECK(!texture::decode_texture_file(std::span(*good).first(size), support));
    }
    Pcg32 random(4);
    for (int round = 0; round < 300; ++round) {
        std::vector<std::byte> bad = *good;
        // Mostly in the header and what follows it, where the offsets and sizes are.
        const u32 most = static_cast<u32>(round % 3 == 0 ? bad.size() : 400);
        bad[random.next() % most] = std::byte{static_cast<u8>(random.next() & 0xFFU)};
        if (const auto read = texture::decode_texture_file(bad, support)) {
            for (const texture::Level& level : read->levels) {
                CHECK(level.offset + level.size <= read->bytes.size());
            }
        }
    }
}

TEST_CASE("textures are cooked once, and again when a setting or the picture changes") {
    const TempDir dir;
    const fs::path source = dir.path() / "paint.png";
    REQUIRE(files::write_bytes(source, png(painted(48, 32, Content::Color))));
    const fs::path definition = dir.path() / "paint.texture.json";
    const fs::path cooked = cook::cooked_texture_path(dir.path() / "cooked", "test.paint");
    CHECK(cooked.filename() == "test.paint.ktx2");
    TextureDef def{.source = "paint.png"};
    const texture::TextureSupport support{};

    const auto first = cook::load_or_cook(def, definition, cooked, support);
    REQUIRE_MESSAGE(first, (first ? "" : first.error().message));
    CHECK(first->cooked);
    CHECK(first->texture.width == 48);
    CHECK(*cook::is_up_to_date(def, definition, cooked));
    const auto second = cook::load_or_cook(def, definition, cooked, support);
    REQUIRE(second);
    CHECK(!second->cooked);
    CHECK(second->texture.bytes == first->texture.bytes);

    const u64 key = *cook::cook_key(def, definition);
    for (const TextureDef& other : {TextureDef{.source = "paint.png", .content = "data"},
                                    TextureDef{.source = "paint.png", .max_size = 32},
                                    TextureDef{.source = "paint.png", .effort = 3}}) {
        CHECK(*cook::cook_key(other, definition) != key);
    }
    def.max_size = 32;
    const auto smaller = cook::load_or_cook(def, definition, cooked, support);
    REQUIRE(smaller);
    CHECK(smaller->cooked);
    CHECK(smaller->texture.width == 24);
    REQUIRE(files::write_bytes(source, png(painted(16, 16, Content::Color))));
    CHECK(!*cook::is_up_to_date(def, definition, cooked));

    def.source = "lost.png";
    CHECK(!cook::load_or_cook(def, definition, cooked, support));
    CHECK(!TextureDef{}.validate());
    CHECK(!TextureDef{.source = "a.png", .content = "smell"}.validate());
    CHECK(!TextureDef{.source = "a.png", .effort = 9}.validate());
}

TEST_CASE("the explorer's boom imports with its joints and its clip") {
    const fs::path file =
        fs::path(PLATO_ASSET_ROOT) / "sandbox" / "models" / "explorer" / "explorer_boom.glb";
    geometry::ImportedMeshDef def{.source = "explorer_boom.glb", .animated = true};
    geometry::Rig rig;
    const auto mesh = cook::import_gltf(file, def, nullptr, &rig);
    REQUIRE_MESSAGE(mesh, (mesh ? "" : mesh.error().message));
    REQUIRE(geometry::check(rig));
    REQUIRE(mesh->skin.size() == mesh->vertices.size());
    CHECK(rig.skeleton.joints.size() == 8);
    CHECK(std::ranges::all_of(mesh->skin, [](const geometry::SkinVertex& s) {
        return s.weights[0] + s.weights[1] + s.weights[2] + s.weights[3] == 255;
    }));
    CHECK(std::ranges::any_of(mesh->vertices,
                              [](const geometry::Vertex& v) { return v.uv.x > 0.5F; }));
    const geometry::AnimationClip* sweep = rig.find_clip("sweep");
    REQUIRE(sweep != nullptr);
    CHECK(sweep->duration == doctest::Approx(16.0F));

    // At rest the joints move nothing.
    std::vector<mat4> joints(8);
    geometry::sample(rig.skeleton, nullptr, 0.0F, joints);
    for (const mat4& joint : joints) {
        for (int c = 0; c < 4; ++c) {
            CHECK(glm::length(joint[c] - mat4(1.0F)[c]) < 1e-5F);
        }
    }
    // The clip bends it, keeps its length joint by joint, and ends where it began.
    std::vector<mat4> start(8);
    std::vector<mat4> end(8);
    geometry::sample(rig.skeleton, sweep, 0.0F, start);
    geometry::sample(rig.skeleton, sweep, sweep->duration, end);
    geometry::sample(rig.skeleton, sweep, 5.0F, joints);
    const vec4 tip(0.0F, 8.0F, 0.0F, 1.0F);
    CHECK(glm::length(vec3(start[7] * tip) - vec3(end[7] * tip)) < 1e-3F);
    CHECK(glm::length(vec3(joints[7] * tip) - vec3(tip)) > 1.0F);
    for (usize j = 0; j + 1 < 8; ++j) {
        const vec4 here(0.0F, static_cast<f32>(j), 0.0F, 1.0F);
        const vec4 next(0.0F, static_cast<f32>(j + 1), 0.0F, 1.0F);
        CHECK(glm::length(vec3(joints[j + 1] * next) - vec3(joints[j] * here)) ==
              doctest::Approx(1.0F).epsilon(0.001));
    }

    // Without "animated" it is a mesh like any other.
    def.animated = false;
    const auto still = cook::import_gltf(file, def);
    REQUIRE(still);
    CHECK(still->skin.empty());
}

TEST_CASE("parts that animated nodes carry follow them, scale and all") {
    const TempDir dir;
    // A triangle on a node that a turning node carries; and one that nothing moves.
    const std::array<vec3, 3> corners{vec3(0.0F), vec3(1.0F, 0.0F, 0.0F), vec3(0.0F, 1.0F, 0.0F)};
    const std::array<f32, 2> times{0.0F, 2.0F};
    const std::array<vec4, 2> turns{vec4(0.0F, 0.0F, 0.0F, 1.0F), vec4(0.0F, 0.0F, 1.0F, 0.0F)};
    std::vector<std::byte> data(76);
    std::memcpy(data.data(), corners.data(), 36);
    std::memcpy(data.data() + 36, times.data(), 8);
    std::memcpy(data.data() + 44, turns.data(), 32);
    REQUIRE(files::write_bytes(dir.path() / "door.bin", data));
    REQUIRE(files::write_text(dir.path() / "door.gltf", R"({"asset":{"version":"2.0"},
"buffers":[{"uri":"door.bin","byteLength":76}],
"bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":8},
               {"buffer":0,"byteOffset":44,"byteLength":32}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3",
              "min":[0,0,0],"max":[1,1,0]},
             {"bufferView":1,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[2]},
             {"bufferView":2,"componentType":5126,"count":2,"type":"VEC4"}],
"meshes":[{"name":"leaf","primitives":[{"attributes":{"POSITION":0}}]}],
"nodes":[{"name":"hinge","children":[1],"translation":[5,0,0]},
         {"name":"leaf","mesh":0,"translation":[1,0,0]},
         {"name":"wall","mesh":0,"translation":[0,3,0]}],
"scenes":[{"nodes":[0,2]}],"scene":0,
"animations":[{"name":"open","samplers":[{"input":1,"output":2}],
               "channels":[{"sampler":0,"target":{"node":0,"path":"rotation"}}]}]})"));
    const geometry::ImportedMeshDef def{.source = "door.gltf", .scale = 2.0F, .animated = true};
    geometry::Rig rig;
    const auto mesh = cook::import_gltf(dir.path() / "door.gltf", def, nullptr, &rig);
    REQUIRE_MESSAGE(mesh, (mesh ? "" : mesh.error().message));
    REQUIRE(mesh->vertices.size() == 6);
    REQUIRE(mesh->skin.size() == 6);
    const geometry::AnimationClip* open = rig.find_clip("open");
    REQUIRE(open != nullptr);
    std::vector<mat4> joints(rig.skeleton.joints.size());
    // Where the leaf's corner at its node's origin and the wall's go: found by their places.
    const auto place = [&](usize v) {
        return vec3(joints[mesh->skin[v].joints[0]] * vec4(mesh->vertices[v].position, 1.0F));
    };
    geometry::sample(rig.skeleton, open, 0.0F, joints);
    usize leaf = 6;
    usize wall = 6;
    for (usize v = 0; v < 6; ++v) {
        leaf = glm::length(place(v) - vec3(12.0F, 0.0F, 0.0F)) < 1e-4F ? v : leaf;
        wall = glm::length(place(v) - vec3(0.0F, 6.0F, 0.0F)) < 1e-4F ? v : wall;
    }
    REQUIRE(leaf < 6);
    REQUIRE(wall < 6);
    geometry::sample(rig.skeleton, open, 2.0F, joints); // half a turn about the hinge, at x = 10
    CHECK(glm::length(place(leaf) - vec3(8.0F, 0.0F, 0.0F)) < 1e-4F);
    CHECK(glm::length(place(wall) - vec3(0.0F, 6.0F, 0.0F)) < 1e-4F);
}
