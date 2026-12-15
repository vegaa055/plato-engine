#include <plato/core/file.hpp>
#include <plato/platform/os.hpp>
#include <plato/render/shader_library.hpp>
#include <plato/rhi/device.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <random>
#include <string>
#include <thread>

#include "background_pass.hpp" // engine/render/src: internal to plato::render

using namespace plato;
using namespace plato::render;
namespace fs = std::filesystem;

TEST_CASE("the shader manifest lists the compiler, its arguments and the shaders") {
    const auto manifest =
        parse_shader_manifest("compiler\tC:/sdk/slangc.exe\n"
                              "arg\t-target\n"
                              "arg\tspirv\n"
                              "include\tC:/src/shaders/lib\n"
                              "shader\tbackground\tC:/src/shaders/background.slang\n"
                              "\n");
    REQUIRE(manifest.has_value());
    CHECK(manifest->compiler == fs::path("C:/sdk/slangc.exe"));
    REQUIRE(manifest->arguments.size() == 2);
    CHECK(manifest->arguments[1] == "spirv");
    REQUIRE(manifest->include_dirs.size() == 1);
    REQUIRE(manifest->shaders.size() == 1);
    CHECK(manifest->shaders[0].name == "background");
    CHECK(manifest->shaders[0].source == fs::path("C:/src/shaders/background.slang"));

    CHECK_FALSE(parse_shader_manifest("arg\t-O2\n").has_value()); // no compiler
    CHECK_FALSE(parse_shader_manifest("compiler\tslangc\nbogus line\n").has_value());
}

TEST_CASE("depfiles: escapes and line continuations") {
    // As slangc writes it on Windows.
    const auto windows = parse_depfile(
        "C\\:\\\\out\\\\bg.spv: C\\:\\\\src\\\\bg.slang C\\:\\\\src\\\\lib\\\\noise.slang\n");
    REQUIRE(windows.size() == 2);
    CHECK(windows[0] == fs::path("C:\\src\\bg.slang"));
    CHECK(windows[1] == fs::path("C:\\src\\lib\\noise.slang"));

    const auto continued = parse_depfile("out.spv : a.slang \\\n  my\\ dir/b.slang\n");
    REQUIRE(continued.size() == 2);
    CHECK(continued[0] == fs::path("a.slang"));
    CHECK(continued[1] == fs::path("my dir/b.slang"));

    CHECK(parse_depfile("").empty());
}

TEST_CASE("starfield offsets stay small and seamless however far the camera goes") {
    const vec2 resolution(1280.0F, 720.0F);
    const BackgroundConstants home = make_background_constants({}, resolution);
    CHECK(home.layer_offsets01 == vec4(0.0F));
    CHECK(home.resolution == resolution);

    // Ten light-hours out: offsets are still wrapped into [0, 256) cells.
    FrameView far;
    far.camera_position = dvec3(1.08e13, -3.3e12, 0.0);
    const BackgroundConstants away = make_background_constants(far, resolution);
    for (const f32 offset : {away.layer_offsets01.x, away.layer_offsets01.y, away.layer_offsets01.z,
                             away.layer_offsets01.w, away.layer_offset2.x, away.layer_offset2.y}) {
        CHECK(offset >= 0.0F);
        CHECK(offset < 256.0F);
    }

    // The near layer repeats every 256 cells x 40 px / 4 px per metre = 2560 m: a camera
    // one period along sees exactly the same sky.
    FrameView a;
    a.camera_position = dvec3(123.25, 0.0, 0.0);
    FrameView b = a;
    b.camera_position.x += 2560.0;
    CHECK(make_background_constants(a, resolution).layer_offsets01.x ==
          doctest::Approx(make_background_constants(b, resolution).layer_offsets01.x));
}

namespace {

constexpr const char* shader_v1 = R"(
struct Constants { float4 color; };
[[vk::push_constant]] Constants constants;
[shader("fragment")]
float4 fs_main() : SV_Target { return constants.color; }
)";

constexpr const char* shader_v2 = R"(
struct Constants { float4 color; float4 tint; };
[[vk::push_constant]] Constants constants;
[shader("fragment")]
float4 fs_main() : SV_Target { return constants.color * constants.tint; }
)";

/// Poll until `done` or ten seconds pass (a compile takes well under one).
template <class Done>
bool poll_until(ShaderLibrary& library, Done done) {
    for (int i = 0; i < 400; ++i) {
        if (done(library.poll())) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    return false;
}

} // namespace

TEST_CASE("hot reload: an edit replaces the module; a broken edit keeps the old one") {
    const fs::path compiler(PLATO_SLANGC);
    if (compiler.empty() || !fs::exists(compiler)) {
        MESSAGE("Skipped: no slangc");
        return;
    }
    auto device =
        rhi::Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }

    std::random_device random;
    const fs::path dir = fs::temp_directory_path() / ("plato_hot_" + std::to_string(random()));
    fs::create_directories(dir);
    const fs::path source = dir / "probe.slang";
    REQUIRE(files::write_text(source, shader_v1).has_value());

    // What the build would have done: compile once and write a manifest.
    const std::vector<std::string> compile = {compiler.string(),
                                              source.string(),
                                              "-target",
                                              "spirv",
                                              "-profile",
                                              "spirv_1_6",
                                              "-fvk-use-entrypoint-name",
                                              "-o",
                                              (dir / "probe.spv").string(),
                                              "-depfile",
                                              (dir / "probe.spv.d").string()};
    auto built = run_process(compile);
    REQUIRE(built.has_value());
    REQUIRE_MESSAGE(built->exit_code == 0, built->output);
    REQUIRE(files::write_text(dir / "probe.manifest",
                              "compiler\t" + compiler.generic_string() +
                                  "\narg\t-target\narg\tspirv\narg\t-profile\narg\tspirv_1_6\n"
                                  "arg\t-fvk-use-entrypoint-name\nshader\tprobe\t" +
                                  source.generic_string() + "\n")
                .has_value());

    {
        auto library = ShaderLibrary::create(*device, {.directory = dir, .hot_reload = true});
        REQUIRE(library.has_value());
        CHECK(library->hot_reload());
        auto loaded = library->load("probe");
        REQUIRE(loaded.has_value());
        const rhi::ShaderModule* probe = *loaded;
        CHECK(probe->reflection().push_constants.size == 16);

        // Edit: the module is replaced in place, so the pointer still works.
        REQUIRE(files::write_text(source, shader_v2).has_value());
        const bool reloaded = poll_until(*library, [](const std::vector<std::string>& changed) {
            return changed.size() == 1 && changed[0] == "probe";
        });
        REQUIRE(reloaded);
        CHECK(probe->reflection().push_constants.size == 32);
        CHECK(library->reloads() == 1);
        CHECK(fs::exists(dir / "hot" / "probe.spv")); // the build's output is untouched

        // Broken edit: logged, counted, and the working module stays.
        REQUIRE(files::write_text(source, "this is not slang").has_value());
        REQUIRE(poll_until(*library, [&](const std::vector<std::string>&) {
            return library->failed_reloads() == 1;
        }));
        CHECK(probe->reflection().push_constants.size == 32);
        CHECK(*probe);
    }
    CHECK(device->validation_counts().errors == 0);

    std::error_code ignored;
    fs::remove_all(dir, ignored);
}
