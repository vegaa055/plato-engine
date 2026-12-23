// The film's choices that need no GPU: how bright a picture is, the exposure that follows
// from it, the sizes bloom goes through; and the sky's axes as the shaders get them.
#include <plato/platform/os.hpp>
#include <plato/rhi/shader.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "exposure.hpp"
#include "film_pass.hpp"
#include "mesh_pass.hpp"
#include "sky_pass.hpp"

using namespace plato;
using namespace plato::render;

namespace {

/// A picture of 10,000 pixels: `share` of them `lit`, the rest `dark`.
std::vector<f32> picture(f32 share, f32 lit, f32 dark = 0.0F) {
    std::vector<f32> pixels(10'000, dark);
    const auto count = static_cast<usize>(share * 10'000.0F);
    for (usize i = 0; i < count; ++i) {
        pixels[i * (pixels.size() / count)] = lit;
    }
    return pixels;
}

f32 metered(std::vector<f32> pixels) {
    const auto light = metered_light(pixels);
    REQUIRE(light);
    return *light;
}

} // namespace

TEST_CASE("the meter goes by what is lit, not by how much black is around it") {
    CHECK(metered(picture(1.0F, 0.5F)) == doctest::Approx(-1.0F));
    CHECK(metered(picture(0.5F, 0.5F)) == doctest::Approx(-1.0F));
    CHECK(metered(picture(0.02F, 0.5F)) == doctest::Approx(-1.0F));
    // A dim sky around it hardly counts.
    CHECK(metered(picture(0.2F, 0.5F, 0.002F)) == doctest::Approx(-1.0F).epsilon(0.1));
    // Everything twice as bright: one stop.
    CHECK(metered(picture(0.2F, 1.0F, 0.004F)) - metered(picture(0.2F, 0.5F, 0.002F)) ==
          doctest::Approx(1.0F).epsilon(1e-4));
}

TEST_CASE("a sun in the picture darkens it, but a small one does not take it over") {
    std::vector<f32> pixels = picture(0.3F, 0.4F, 0.01F);
    const f32 without = metered(pixels);
    pixels[1] = 50'000.0F;
    const f32 distant = metered(pixels);
    CHECK(distant > without);
    CHECK(distant < without + 0.1F);
    for (usize i = 0; i < 300; ++i) {
        pixels[i] = 100.0F; // three in a hundred
    }
    CHECK(metered(pixels) > without + 4.0F);
}

TEST_CASE("the meter survives pictures with nothing, or nonsense, in them") {
    std::vector<f32> none;
    CHECK_FALSE(metered_light(none));
    std::vector<f32> black(1000, 0.0F);
    CHECK_FALSE(metered_light(black));
    std::vector<f32> one{0.5F};
    CHECK(metered_light(one));
    std::vector<f32> pixels = picture(1.0F, 0.5F);
    pixels[5] = std::numeric_limits<f32>::quiet_NaN();
    pixels[6] = -std::numeric_limits<f32>::infinity();
    pixels[7] = std::numeric_limits<f32>::infinity();
    const auto light = metered_light(pixels);
    REQUIRE(light);
    CHECK(*light == doctest::Approx(-1.0F).epsilon(0.01));
}

TEST_CASE("exposure: fixed unless it is automatic") {
    ExposureControl control;
    CHECK(control.update({.stops = 1.5F}, 3.0F, 0.1F) == 1.5F);
    CHECK(control.update({}, std::nullopt, 0.1F) == 0.0F);
}

TEST_CASE("exposure: takes the first picture as it is, then comes to each in its time") {
    const Exposure settings{
        .automatic = true, .min_stops = -8.0F, .max_stops = 8.0F, .seconds = 0.5F};
    ExposureControl control;
    CHECK(control.update(settings, std::nullopt, 0.01F) == 0.0F); // nothing metered yet
    const f32 bright = stops_for(1.0F);
    CHECK(control.update(settings, 1.0F, 0.01F) == doctest::Approx(bright));
    // Three stops darker: after one time constant, 63% of the way, in however many steps.
    ExposureControl once = control;
    CHECK(once.update(settings, -2.0F, 0.5F) == doctest::Approx(bright + 3.0F * 0.63212F));
    for (int i = 0; i < 50; ++i) {
        control.update(settings, -2.0F, 0.01F);
    }
    CHECK(control.stops() == doctest::Approx(once.stops()).epsilon(1e-3));
    // With nothing to go by it stays.
    const f32 before = control.stops();
    CHECK(control.update(settings, std::nullopt, 1.0F) == before);
    // After a cut the next picture counts at once.
    control.cut();
    CHECK(control.update(settings, 4.0F, 0.01F) == doctest::Approx(stops_for(4.0F)));
}

TEST_CASE("exposure: stays between its limits, and `stops` comes on top") {
    const Exposure settings{
        .stops = 0.5F, .automatic = true, .min_stops = -1.0F, .max_stops = 2.0F, .seconds = 0.0F};
    ExposureControl control;
    CHECK(control.update(settings, -20.0F, 0.1F) == 2.5F);
    CHECK(control.update(settings, 20.0F, 0.1F) == -0.5F);
}

TEST_CASE("bloom goes down by halves to a few pixels, whatever the picture's size") {
    const auto sizes = bloom_sizes({.width = 1280, .height = 720});
    REQUIRE(sizes.size() == 7);
    CHECK(sizes.front().width == 640);
    CHECK(sizes.front().height == 360);
    CHECK(sizes.back().height == 5);
    CHECK(bloom_sizes({.width = 15360, .height = 8640}).size() == 8);
    for (const VkExtent2D small : {VkExtent2D{1, 1}, VkExtent2D{4000, 1}, VkExtent2D{3, 9}}) {
        const auto few = bloom_sizes(small);
        REQUIRE(few.size() == 1);
        CHECK(few[0].width >= 1);
        CHECK(few[0].height >= 1);
    }
}

TEST_CASE("the shaders look up the sky's light in the sky's own axes") {
    FrameView view;
    view.sky.background_color = vec3(0.1F, 0.2F, 0.3F);
    view.lighting.sky_light = 2.0F;
    // From the world's axes to the sky's: the world's +z is the sky's +x.
    view.sky_orientation = glm::angleAxis(glm::radians(90.0), dvec3(0.0, 1.0, 0.0));
    GpuFrame frame = make_frame(view.lighting);
    CHECK(frame.sky_light == vec4(0.0F)); // none unless it is set
    set_sky_light(frame, view);
    const vec3 world(0.0F, 0.0F, 1.0F);
    const vec3 sky(glm::dot(vec3(frame.sky_x), world), glm::dot(vec3(frame.sky_y), world),
                   glm::dot(vec3(frame.sky_z), world));
    CHECK(glm::length(vec3(view.sky_orientation * dvec3(world)) - sky) < 1e-5F);
    CHECK(glm::length(sky - vec3(1.0F, 0.0F, 0.0F)) < 1e-5F);
    CHECK(frame.sky_light == vec4(0.2F, 0.4F, 0.6F, 2.0F));
}

TEST_CASE("the film's shaders take what the C++ side gives them") {
    struct Expected {
        std::string_view shader;
        usize constants;
        usize images;
    };
    for (const Expected& expected :
         {Expected{"film", sizeof(FilmConstants), 2}, Expected{"bloom", sizeof(BloomConstants), 1},
          Expected{"sky_light", sizeof(SkyLightConstants), 1}}) {
        CAPTURE(expected.shader);
        const auto path =
            executable_directory() / "shaders" / (std::string(expected.shader) + ".spv");
        if (!std::filesystem::exists(path)) {
            MESSAGE("no compiled shaders (no Vulkan SDK): skipped");
            return;
        }
        const auto code = rhi::load_spirv(path);
        REQUIRE(code);
        const auto reflection = rhi::reflect_spirv(*code);
        REQUIRE(reflection);
        CHECK(reflection->push_constants.size == expected.constants);
        REQUIRE(reflection->bindings.size() == expected.images);
        for (u32 i = 0; i < expected.images; ++i) {
            CHECK(reflection->bindings[i].binding == i);
            CHECK(reflection->bindings[i].type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
        }
    }
}
