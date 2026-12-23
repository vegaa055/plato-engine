// The space look's maths: shadow cascades, the starfield, the sky's cube faces and the
// environment definition (no GPU needed).
#include <plato/core/file.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/render/camera.hpp>
#include <plato/render/environment.hpp>
#include <plato/render/material.hpp>
#include <plato/render/starfield.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <vector>

#include "cull_pass.hpp"       //
#include "mesh_pass.hpp"       // engine/render/src: internal to plato::render
#include "shadow_cascades.hpp" //
#include "sky_pass.hpp"        //

using namespace plato;
using namespace plato::render;

namespace {

constexpr f32 aspect = 16.0F / 9.0F;

/// The eight corners of the view frustum's slice from `near` to `far`, camera-relative.
std::array<dvec3, 8> slice_corners(const Camera& camera, f64 near, f64 far) {
    const f64 tan_half = std::tan(camera.vertical_fov * 0.5);
    std::array<dvec3, 8> corners{};
    usize i = 0;
    for (const f64 d : {near, far}) {
        for (const f64 x : {-1.0, 1.0}) {
            for (const f64 y : {-1.0, 1.0}) {
                corners[i++] = camera.forward() * d +
                               camera.right() * (x * d * tan_half * static_cast<f64>(aspect)) +
                               camera.up() * (y * d * tan_half);
            }
        }
    }
    return corners;
}

Camera test_camera(dvec3 position, dvec3 look_direction) {
    Camera camera;
    camera.position = position;
    FreeFlyController controller;
    controller.look_at(camera, position + look_direction);
    return camera;
}

Lighting test_lighting() {
    Lighting lighting;
    lighting.sun_direction = vec3(0.55F, 0.6F, 0.45F);
    lighting.shadows.distance = 200.0F;
    lighting.shadows.cascades = 4;
    return lighting;
}

} // namespace

TEST_CASE("cascade splits run from near to the shadow distance, growing") {
    for (const f32 split : {0.0F, 0.5F, 1.0F}) {
        CAPTURE(split);
        const auto splits = cascade_splits(0.05F, 200.0F, 4, split);
        CHECK(splits[0] == 0.05F);
        CHECK(splits[4] == 200.0F);
        for (usize i = 1; i <= 4; ++i) {
            CHECK(splits[i] > splits[i - 1]);
        }
    }
    // Even spacing at 0; at 1, logarithmic from 1% of the distance (not the near plane,
    // which would leave the first cascade a few centimetres deep).
    CHECK(cascade_splits(0.0F, 100.0F, 2, 0.0F)[1] == doctest::Approx(50.0F).epsilon(1e-3));
    CHECK(cascade_splits(0.05F, 100.0F, 2, 1.0F)[1] == doctest::Approx(10.0F));
    // The count is clamped to 1-4.
    CHECK(cascade_splits(0.1F, 10.0F, 9, 0.5F)[max_cascades] == 10.0F);
}

TEST_CASE("each cascade holds its whole slice of the view, inside its depth range") {
    const Lighting lighting = test_lighting();
    for (const dvec3 look : {dvec3(0, 0, -1), dvec3(1, 0.3, 0.2), dvec3(-0.4, -1, 0.1),
                             dvec3(0.55, 0.6, 0.45), dvec3(-0.55, -0.6, -0.45)}) {
        CAPTURE(look);
        const Camera camera = test_camera(dvec3(12.0, -3.0, 40.0), look);
        const CascadeSet set = fit_cascades(camera, aspect, lighting, 2048);
        REQUIRE(set.count == 4);
        f64 near = camera.near;
        for (u32 c = 0; c < set.count; ++c) {
            CAPTURE(c);
            const ShadowCascade& cascade = set.cascades[c];
            CHECK(cascade.texel == doctest::Approx(2.0F * cascade.radius / 2048.0F));
            for (const dvec3& corner : slice_corners(camera, near, static_cast<f64>(cascade.far))) {
                const vec4 clip = cascade.clip_from_world * vec4(vec3(corner), 1.0F);
                CHECK(std::abs(clip.x) <= 1.0F);
                CHECK(std::abs(clip.y) <= 1.0F);
                CHECK(clip.z >= -1e-5F);
                CHECK(clip.z <= 1.0F);
            }
            near = static_cast<f64>(cascade.far);
        }
        CHECK(set.cascades[3].far == 200.0F);
    }
}

TEST_CASE("cascade depth is reverse-Z: larger toward the sun") {
    const Lighting lighting = test_lighting();
    const Camera camera = test_camera(dvec3(0.0), dvec3(0, 0, -1));
    const ShadowCascade cascade = fit_cascades(camera, aspect, lighting, 1024).cascades[1];
    const vec3 to_sun = glm::normalize(lighting.sun_direction);
    const vec3 centre = vec3(camera.forward()) * (0.5F * cascade.far);
    const f32 depth = (cascade.clip_from_world * vec4(centre, 1.0F)).z;
    const f32 nearer_sun = (cascade.clip_from_world * vec4(centre + to_sun * 10.0F, 1.0F)).z;
    CHECK(nearer_sun > depth);
    CHECK(nearer_sun - depth == doctest::Approx(10.0F * cascade.clip_per_metre.z));
}

TEST_CASE("a cascade's size never changes as the camera turns") {
    const Lighting lighting = test_lighting();
    const CascadeSet first =
        fit_cascades(test_camera(dvec3(0.0), dvec3(0, 0, -1)), aspect, lighting, 2048);
    for (const dvec3 look : {dvec3(1, 0, 0), dvec3(0.3, 0.9, -0.2), dvec3(-1, -1, 1)}) {
        const CascadeSet turned =
            fit_cascades(test_camera(dvec3(0.0), look), aspect, lighting, 2048);
        for (u32 c = 0; c < first.count; ++c) {
            CHECK(turned.cascades[c].radius == first.cascades[c].radius);
            CHECK(turned.cascades[c].texel == first.cascades[c].texel);
        }
    }
}

TEST_CASE("cascade texels stay put on the world as the camera moves, even far out") {
    // A fixed point lands a whole number of texels apart in the map as the camera
    // moves: the grid is the world's, so shadow edges do not crawl. Tested a long way
    // from the origin too, where positions only survive in double precision.
    const Lighting lighting = test_lighting();
    for (const dvec3 base : {dvec3(0.0), dvec3(3.0e6, -1.2e6, 7.5e5)}) {
        CAPTURE(base);
        const dvec3 point = base + dvec3(20.0, 5.0, -60.0);
        const auto texel_position = [&](const Camera& camera) {
            const ShadowCascade cascade = fit_cascades(camera, aspect, lighting, 2048).cascades[1];
            const vec4 clip = cascade.clip_from_world * vec4(vec3(point - camera.position), 1.0F);
            return vec2(clip.x, clip.y) * 1024.0F; // in texels
        };
        const Camera start = test_camera(base, dvec3(0.2, 0.1, -1));
        const vec2 before = texel_position(start);
        for (const dvec3 step :
             {dvec3(0.013, 0.0, 0.0), dvec3(0.31, -0.17, 0.05), dvec3(-1.7, 2.3, 0.9)}) {
            Camera moved = start;
            moved.position += step;
            const vec2 shift = texel_position(moved) - before;
            CAPTURE(step);
            CHECK(std::abs(shift.x - std::round(shift.x)) < 0.02F);
            CHECK(std::abs(shift.y - std::round(shift.y)) < 0.02F);
        }
    }
}

TEST_CASE("no cascades when shadows are off, the map is empty or there is no sun") {
    const Camera camera = test_camera(dvec3(0.0), dvec3(0, 0, -1));
    Lighting lighting = test_lighting();
    CHECK(fit_cascades(camera, aspect, lighting, 0).count == 0);
    lighting.shadows.enabled = false;
    CHECK(fit_cascades(camera, aspect, lighting, 2048).count == 0);
    lighting = test_lighting();
    lighting.sun_direction = vec3(0.0F);
    CHECK(fit_cascades(camera, aspect, lighting, 2048).count == 0);
    lighting = test_lighting();
    lighting.shadows.cascades = 2;
    CHECK(fit_cascades(camera, aspect, lighting, 2048).count == 2);
}

TEST_CASE("casters count for a cascade from the sun's side through its far side") {
    const Lighting lighting = test_lighting();
    const Camera camera = test_camera(dvec3(0.0), dvec3(0, 0, -1));
    const ShadowCascade cascade = fit_cascades(camera, aspect, lighting, 2048).cascades[1];
    const vec3 to_sun = glm::normalize(lighting.sun_direction);
    const vec3 inside = vec3(camera.forward()) * (0.8F * cascade.far);
    vec3 across = glm::normalize(glm::cross(to_sun, vec3(0.0F, 0.0F, 1.0F)));
    // As cull.slang asks.
    const auto caster_in_cascade =
        [planes = view_planes(cascade.clip_from_world, true)](const vec3& centre, f32 radius) {
            return std::ranges::all_of(planes, [&](const vec4& plane) {
                return glm::dot(vec3(plane), centre) + plane.w >= -radius;
            });
        };

    CHECK(caster_in_cascade(inside, 1.0F));
    // Between the sun and the slice, within reach: it shades the slice.
    CHECK(caster_in_cascade(inside + to_sun * 500.0F, 1.0F));
    CHECK_FALSE(caster_in_cascade(inside + to_sun * 5000.0F, 1.0F));
    // Beyond the slice, away from the sun: nothing there to shade.
    CHECK_FALSE(caster_in_cascade(inside - to_sun * (3.0F * cascade.radius), 1.0F));
    // Off to the side, unless big enough to reach in.
    const vec3 aside = inside + across * (2.0F * cascade.radius);
    CHECK_FALSE(caster_in_cascade(aside, 1.0F));
    CHECK(caster_in_cascade(aside, 1.5F * cascade.radius));
}

TEST_CASE("the frame carries the cascades to the shaders") {
    const Lighting lighting = test_lighting();
    const CascadeSet set =
        fit_cascades(test_camera(dvec3(0.0), dvec3(0, 0, -1)), aspect, lighting, 2048);
    const GpuFrame frame = make_frame(lighting, set, 2048);
    CHECK(frame.shadow.x == 4.0F);
    CHECK(frame.shadow.w == 200.0F);
    CHECK(frame.shadow2.x == doctest::Approx(1.0F / 2048.0F));
    CHECK(frame.cascades[2] == set.cascades[2].clip_from_world);
    CHECK(frame.cascade_texels[3] == set.cascades[3].texel);
    CHECK(frame.cascade_depth_scale[0] == set.cascades[0].clip_per_metre.z);
    CHECK(make_frame(lighting).shadow.x == 0.0F); // no cascades: no shadows
}

TEST_CASE("starfields: the same seed gives the same stars, all on the unit sphere") {
    const StarFieldDesc desc{.seed = 7, .count = 5000};
    const std::vector<Star> stars = generate_starfield(desc);
    REQUIRE(stars.size() == 5000);
    const std::vector<Star> again = generate_starfield(desc);
    CHECK(std::ranges::equal(stars, again, [](const Star& a, const Star& b) {
        return a.direction == b.direction && a.magnitude == b.magnitude && a.color == b.color;
    }));
    const std::vector<Star> other = generate_starfield({.seed = 8, .count = 5000});
    CHECK(other[0].direction != stars[0].direction);

    for (const Star& star : stars) {
        CHECK(glm::length(star.direction) == doctest::Approx(1.0F).epsilon(1e-5));
        CHECK(star.magnitude >= brightest_magnitude);
        CHECK(star.magnitude <= faintest_magnitude);
        CHECK(std::max({star.color.r, star.color.g, star.color.b}) ==
              doctest::Approx(1.0F).epsilon(1e-4));
        CHECK(star.temperature >= 2000.0F);
        CHECK(star.temperature <= 31000.0F);
    }
}

TEST_CASE("faint stars far outnumber bright ones, and crowd into the galactic band") {
    const StarFieldDesc desc{.seed = 3,
                             .count = 20000,
                             .galactic_pole = vec3(0.0F, 2.0F, 0.0F),
                             .band_width = 0.2F,
                             .galactic_share = 0.5F};
    const std::vector<Star> stars = generate_starfield(desc);
    const auto count_if = [&](auto predicate) {
        return static_cast<usize>(std::ranges::count_if(stars, predicate));
    };
    const usize bright = count_if([](const Star& s) { return s.magnitude < 3.0F; });
    const usize faint = count_if([](const Star& s) { return s.magnitude >= 5.5F; });
    CHECK(faint > 10 * bright);
    CHECK(bright > 0);

    // Within 0.2 rad of the band's plane: 20% of a uniform sky; here, half the stars
    // are in the band (most of them that close) on top of the uniform rest.
    const usize in_band =
        count_if([](const Star& s) { return std::abs(std::asin(s.direction.y)) < 0.2F; });
    CHECK(static_cast<f32>(in_band) / static_cast<f32>(stars.size()) > 0.4F);
    // No band: about the uniform share.
    const std::vector<Star> plain =
        generate_starfield({.seed = 3, .count = 20000, .galactic_share = 0.0F});
    const auto plain_band = std::ranges::count_if(
        plain, [](const Star& s) { return std::abs(std::asin(s.direction.y)) < 0.2F; });
    CHECK(static_cast<f32>(plain_band) / 20000.0F == doctest::Approx(0.199F).epsilon(0.08));
}

TEST_CASE("black bodies: cool stars are red, hot ones blue") {
    const vec3 cool = blackbody_color(3000.0F);
    const vec3 sun = blackbody_color(5800.0F);
    const vec3 hot = blackbody_color(20000.0F);
    CHECK(cool.r == doctest::Approx(1.0F));
    CHECK(cool.b < 0.3F);
    CHECK(sun.r >= sun.b);
    CHECK(sun.b > 0.6F);
    CHECK(hot.b == doctest::Approx(1.0F));
    CHECK(hot.r < hot.b);
    for (const f32 kelvin : {1000.0F, 4000.0F, 6600.0F, 9000.0F, 40000.0F}) {
        const vec3 c = blackbody_color(kelvin);
        CHECK(std::max({c.r, c.g, c.b}) == doctest::Approx(1.0F));
        CHECK(std::min({c.r, c.g, c.b}) >= 0.0F);
    }
    CHECK(star_flux(0.0F) == doctest::Approx(1.0F));
    CHECK(star_flux(5.0F) == doctest::Approx(0.01F));
    CHECK(star_flux(-2.5F) == doctest::Approx(10.0F));
}

TEST_CASE("cube faces: a direction's face and coordinates lead back to it") {
    for (u32 face = 0; face < 6; ++face) {
        // st runs over [-1, 1]; the direction ends on the cube (length not 1), and
        // any length samples the same texel.
        for (const vec2 st : {vec2(0.0F), vec2(-0.8F, 0.6F), vec2(0.95F, -0.99F)}) {
            CAPTURE(face);
            CAPTURE(st);
            const vec3 direction = cube_direction(face, st);
            CHECK(std::max({std::abs(direction.x), std::abs(direction.y), std::abs(direction.z)}) ==
                  1.0F);
            vec2 back{0.0F};
            CHECK(cube_face(direction * 3.5F, back) == face);
            CHECK(back.x == doctest::Approx(st.x).epsilon(1e-4));
            CHECK(back.y == doctest::Approx(st.y).epsilon(1e-4));
        }
    }
    // Vulkan's order: +x, -x, +y, -y, +z, -z, each face's centre on its axis.
    CHECK(cube_direction(0, vec2(0.0F)) == vec3(1.0F, 0.0F, 0.0F));
    CHECK(cube_direction(3, vec2(0.0F)) == vec3(0.0F, -1.0F, 0.0F));
    CHECK(cube_direction(5, vec2(0.0F)) == vec3(0.0F, 0.0F, -1.0F));
}

TEST_CASE("environments are data: plato.Environment reads from JSON and is checked") {
    reflect::TypeRegistry types;
    REQUIRE(register_types(types));
    const auto def = reflect::from_json<EnvironmentDef>(types, R"({
        "$type": "plato.Environment@1",
        "lighting": {"sun_direction": [0, 0, 2], "shadows": {"cascades": 2, "distance": 80}},
        "sky": {"star_count": 500, "sun_diameter": 2},
        "film": {"exposure": {"stops": -1.5, "automatic": true}, "tone": "agx"}
    })");
    REQUIRE(def);
    CHECK(def->lighting.sun_direction == vec3(0.0F, 0.0F, 2.0F));
    CHECK(def->lighting.shadows.cascades == 2);
    CHECK(def->lighting.shadows.distance == 80.0F);
    CHECK(def->lighting.shadows.softness == Shadows{}.softness); // defaults kept
    CHECK(def->sky.star_count == 500);
    CHECK(def->film.exposure.stops == -1.5F);
    CHECK(def->film.exposure.automatic);
    CHECK(def->film.exposure.max_stops == Exposure{}.max_stops);
    CHECK(def->film.tone == "agx");
    CHECK(def->film.bloom.strength == Bloom{}.strength);
    CHECK(def->validate());

    CHECK(EnvironmentDef{}.validate());
    EnvironmentDef bad;
    bad.lighting.sun_direction = vec3(0.0F);
    CHECK_FALSE(bad.validate());
    bad = {};
    bad.lighting.shadows.cascades = 5;
    CHECK_FALSE(bad.validate());
    bad = {};
    bad.sky.star_count = 1'000'000;
    CHECK_FALSE(bad.validate());
    bad = {};
    bad.sky.galactic_pole = vec3(0.0F);
    CHECK_FALSE(bad.validate());
    bad = {};
    bad.film.tone = "sepia";
    CHECK_FALSE(bad.validate());
    bad = {};
    bad.film.bloom.strength = 1.5F;
    CHECK_FALSE(bad.validate());
    bad = {};
    bad.film.exposure.min_stops = 3.0F; // above max_stops
    CHECK_FALSE(bad.validate());
    bad = {};
    bad.lighting.sky_light = -1.0F;
    CHECK_FALSE(bad.validate());
}

TEST_CASE("star catalogues: real stars, where they are in the engine's sky") {
    reflect::TypeRegistry types;
    REQUIRE(register_types(types));
    const auto text = files::read_text(std::string(PLATO_ASSET_ROOT) + "/sky/hyg.stars.json");
    REQUIRE(text);
    const auto catalog = reflect::from_json<StarCatalogDef>(types, *text);
    REQUIRE_MESSAGE(catalog, (catalog ? std::string() : catalog.error().message));
    REQUIRE(catalog->validate());
    CHECK(catalog->credit.find("CC BY-SA 4.0") != std::string::npos);
    const std::vector<Star> stars = stars_of(*catalog);
    CHECK(stars.size() > 8500); // about 9000 can be seen
    CHECK(stars.size() < 9500);
    for (const Star& star : stars) {
        CHECK(glm::length(star.direction) == doctest::Approx(1.0F).epsilon(1e-5));
    }
    // Brightest first: Sirius, 39.6 degrees south of the ecliptic, white; and Polaris, 23.4
    // degrees from the ecliptic's pole less its own 0.7 or so.
    CHECK(stars[0].magnitude == doctest::Approx(-1.44F));
    CHECK(glm::degrees(std::asin(stars[0].direction.y)) == doctest::Approx(-39.6F).epsilon(0.002));
    CHECK(stars[0].temperature > 9000.0F);
    const vec3 celestial_pole(0.0F, 0.917482F, -0.397777F);
    const auto polaris = std::ranges::max_element(stars, {}, [&](const Star& star) {
        return star.magnitude < 2.5F ? glm::dot(star.direction, celestial_pole) : -1.0F;
    });
    CHECK(polaris->magnitude == doctest::Approx(1.97F).epsilon(0.02));
    CHECK(glm::dot(polaris->direction, celestial_pole) > std::cos(glm::radians(0.8F)));

    CHECK(star_temperature(0.65F) == doctest::Approx(5780.0F).epsilon(0.02)); // the Sun's
    CHECK(star_temperature(1.85F) < 3700.0F);                                 // Betelgeuse's
    CHECK(StarCatalogDef{}.validate());
    CHECK_FALSE(StarCatalogDef{.credit = "", .stars = {vec4(400.0F, 0.0F, 1.0F, 0.0F)}}.validate());
    CHECK_FALSE(StarCatalogDef{.credit = "", .stars = {vec4(0.0F, -91.0F, 1.0F, 0.0F)}}.validate());
}

TEST_CASE("a turned view frame turns the sky, the stars and the sun's disc with it") {
    FrameView view;
    view.camera.orientation = dquat(1.0, 0.0, 0.0, 0.0);   // looking down -z of its frame
    view.lighting.sun_direction = vec3(0.0F, 0.0F, -1.0F); // ahead, in the view's axes
    const BackgroundConstants still = make_background_constants(view, vec2(1280.0F, 720.0F));
    CHECK(glm::length(vec3(still.camera_forward) - vec3(0, 0, -1)) < 1e-6F);

    // The view's frame turned a quarter about +y in the sky's axes: the camera looks
    // down the sky's -x, and the sun (still ahead in the view) is there in the sky.
    view.sky_orientation = glm::angleAxis(std::numbers::pi / 2.0, dvec3(0.0, 1.0, 0.0));
    const BackgroundConstants turned = make_background_constants(view, vec2(1280.0F, 720.0F));
    CHECK(glm::length(vec3(turned.camera_forward) - vec3(-1, 0, 0)) < 1e-6F);
    CHECK(glm::length(vec3(turned.sun_direction) - vec3(-1, 0, 0)) < 1e-6F);
    CHECK(glm::dot(vec3(turned.camera_forward), vec3(turned.sun_direction)) ==
          doctest::Approx(1.0F)); // still straight ahead
}
