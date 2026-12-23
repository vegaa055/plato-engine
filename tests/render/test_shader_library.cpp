#include <plato/core/file.hpp>
#include <plato/platform/os.hpp>
#include <plato/render/shader_library.hpp>
#include <plato/rhi/device.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <random>
#include <string>
#include <thread>

#include "sky_pass.hpp" // engine/render/src: internal to plato::render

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
    CHECK(manifest->shaders[0].arguments == manifest->arguments);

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

TEST_CASE("the sky depends on where the camera looks, never on where it is") {
    const vec2 resolution(1280.0F, 720.0F);
    FrameView view;
    view.lighting.sun_direction = vec3(0.0F, 2.0F, 0.0F);
    view.sky.sun_diameter = 0.5F;
    const f32 tan_half = std::tan(0.5F * glm::radians(60.0F));
    const BackgroundConstants home = make_background_constants(view, resolution);
    CHECK(home.camera_forward.x == doctest::Approx(0.0F));
    CHECK(home.camera_forward.z == doctest::Approx(-1.0F));
    CHECK(home.sun_direction == vec4(0.0F, 1.0F, 0.0F, 0.0F)); // made unit
    CHECK(home.sun_radius == doctest::Approx(glm::radians(0.25F)));
    CHECK(home.base_color == vec4(view.sky.background_color, view.sky.sun_brightness));
    CHECK(home.camera_up.y == doctest::Approx(tan_half));
    CHECK(home.camera_right.x == doctest::Approx(tan_half * 1280.0F / 720.0F));
    CHECK(home.pixel_angle == doctest::Approx(2.0F * tan_half / 720.0F));
    CHECK(home.resolution == resolution);

    // Ten light-hours away, the sky is the same: the stars are infinitely far.
    FrameView away = view;
    away.camera.position = dvec3(1.08e13, -3.3e12, 4.0e11);
    const BackgroundConstants far = make_background_constants(away, resolution);
    CHECK(far.camera_forward == home.camera_forward);
    CHECK(far.camera_right == home.camera_right);
    CHECK(far.camera_up == home.camera_up);
    CHECK(far.sun_direction == home.sun_direction);

    // Turning does change it.
    FrameView turned = view;
    FreeFlyController controller;
    controller.look_at(turned.camera, dvec3(1.0, 0.0, 0.0));
    const BackgroundConstants right = make_background_constants(turned, resolution);
    CHECK(right.camera_forward.x == doctest::Approx(1.0F));
    CHECK(right.camera_right.z == doctest::Approx(tan_half * 1280.0F / 720.0F));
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
    // Other targets' shaders, with arguments that this one would not compile with.
    for (const char* other : {"another", "yet_another"}) {
        REQUIRE(files::write_text(dir / (std::string(other) + ".slang"), shader_v1).has_value());
        REQUIRE(files::write_text(dir / (std::string(other) + ".spv"), "built").has_value());
        REQUIRE(files::write_text(dir / (std::string(other) + ".manifest"),
                                  "compiler\t" + compiler.generic_string() +
                                      "\narg\t-no-such-argument\nshader\t" + other + "\t" +
                                      (dir / (std::string(other) + ".slang")).generic_string() +
                                      "\n")
                    .has_value());
    }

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
