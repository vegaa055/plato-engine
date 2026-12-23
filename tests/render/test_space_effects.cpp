// What lies between things (ADR 0043): air, rings, eclipses, nebulae and plumes. The CPU's
// side against what is known of the real ones, and the shaders against the CPU's.
#include <plato/core/random.hpp>
#include <plato/platform/os.hpp>
#include <plato/render/atmosphere.hpp>
#include <plato/render/renderer.hpp>
#include <plato/render/rings.hpp>
#include <plato/render/shader_library.hpp>
#include <plato/render/space.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/descriptors.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/shader.hpp>
#include <plato/rhi/upload.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "gpu.hpp"
#include "media_pass.hpp"
#include "space_data.hpp"

using namespace plato;
using namespace plato::render;
using namespace plato::test;

namespace {

constexpr f64 earth = 6.371e6;

dvec3 sun_at(f64 elevation_degrees) {
    const f64 angle = glm::radians(elevation_degrees);
    return {std::cos(angle), std::sin(angle), 0.0};
}

RingsDef two_rings() {
    return {.bands = {{.radius = 8e6, .depth = 0.5F, .color = vec3(0.6F)},
                      {.radius = 10e6, .depth = 0.5F, .color = vec3(0.6F)},
                      {.radius = 10e6, .depth = 0.0F, .color = vec3(0.6F)},
                      {.radius = 11e6, .depth = 0.0F, .color = vec3(0.6F)},
                      {.radius = 11e6, .depth = 2.0F, .color = vec3(0.8F)},
                      {.radius = 14e6, .depth = 2.0F, .color = vec3(0.8F)}}};
}

} // namespace

TEST_CASE("air: the table of what comes through holds what is worked out") {
    const Air air(AtmosphereDef{}, earth);
    Pcg32 random(3);
    f32 worst = 0.0F;
    for (int i = 0; i < 2000; ++i) {
        const f64 r = random.uniform(earth, air.top());
        // Down to the ground's edge, not through the ground.
        const f64 horizon = -std::sqrt(1.0 - earth * earth / (r * r));
        const f64 mu = random.uniform(horizon, 1.0);
        const vec3 off = glm::abs(air.through(r, mu) - air.through_exact(r, mu));
        worst = std::max({worst, off.x, off.y, off.z});
    }
    MESSAGE("off by at most ", worst);
    CHECK(worst < 0.01F);
    CHECK(air.through(air.top(), 1.0).x > 0.999F);
}

TEST_CASE("air: the sky is blue, the setting sun red, and the light is the real one's") {
    const Air air(AtmosphereDef{}, earth);
    const dvec3 eye(0.0, earth + 2.0, 0.0);
    const auto up = air.look(eye, dvec3(0.0, 1.0, 0.0), 1e9, sun_at(50.0));
    CHECK(up.light.z > 1.8F * up.light.y);
    CHECK(up.light.y > 1.5F * up.light.x);
    // A clear sky's diffuse light is 10-20% of the sun's on level ground.
    const f64 mu = std::sin(glm::radians(50.0));
    const f64 direct = static_cast<f64>(air.through(earth, mu).y) * mu;
    const f64 sky = static_cast<f64>(air.gathered(earth, mu).y);
    MESSAGE("green: ", direct, " straight, ", sky, " from the sky");
    CHECK(sky > 0.08 * direct);
    CHECK(sky < 0.25 * direct);
    // Straight down through all of it: optical depths of 0.05 to 0.3.
    CHECK(air.through(earth, 1.0).x == doctest::Approx(0.93).epsilon(0.03));
    CHECK(air.through(earth, 1.0).z == doctest::Approx(0.76).epsilon(0.03));

    const vec3 low = air.through(earth, std::sin(glm::radians(0.5)));
    CHECK(low.x > 3.0F * low.y);
    CHECK(low.y > 3.0F * low.z);
    const auto beside = air.look(eye, sun_at(1.0), 1e9, sun_at(0.5));
    CHECK(beside.light.x > beside.light.y);
    CHECK(beside.light.y > beside.light.z);
    // Night.
    const auto night = air.look(eye, dvec3(0.0, 1.0, 0.0), 1e9, sun_at(-30.0));
    CHECK(night.light.z < 1e-4F * up.light.z);
}

TEST_CASE("air that swallows nothing makes no light of its own") {
    AtmosphereDef def;
    def.mie_absorption = vec3(0.0F);
    def.absorption = vec3(0.0F);
    def.ground_color = vec3(0.0F);
    const Air air(def, earth);
    for (const f64 mu : {0.1, 0.3, 0.6, 1.0}) {
        CAPTURE(mu);
        const vec3 through = air.through(earth, mu) * static_cast<f32>(mu);
        const vec3 all = through + air.gathered(earth, mu);
        for (int c = 0; c < 3; ++c) {
            CHECK(all[c] < static_cast<f32>(mu) * 1.01F);
            // What is lost goes back up: about half of what is scattered.
            CHECK(all[c] - through[c] > 0.35F * (static_cast<f32>(mu) - through[c]));
        }
    }
}

TEST_CASE("air: a ray in two parts is the ray, and few steps are enough") {
    const Air air(AtmosphereDef{}, earth);
    const dvec3 eye(0.0, earth + 1000.0, 0.0);
    const dvec3 sun = sun_at(20.0);
    const dvec3 ahead = glm::normalize(dvec3(1.0, 0.05, 0.3));
    const auto whole = air.look(eye, ahead, 2e5, sun, 512);
    const auto first = air.look(eye, ahead, 3e4, sun, 512);
    const auto rest = air.look(eye + ahead * 3e4, ahead, 1.7e5, sun, 512);
    for (int c = 0; c < 3; ++c) {
        CHECK(first.light[c] + first.through[c] * rest.light[c] ==
              doctest::Approx(whole.light[c]).epsilon(0.005));
        CHECK(first.through[c] * rest.through[c] ==
              doctest::Approx(whole.through[c]).epsilon(0.005));
    }

    for (const u32 steps : {8U, 12U, 16U, 20U, 24U, 32U}) {
        Pcg32 random(9);
        f64 worst = 0.0;
        f64 sum = 0.0;
        constexpr int rays = 1500;
        for (int i = 0; i < rays; ++i) {
            const f64 height = std::pow(10.0, random.uniform(0.3, 7.0));
            const dvec3 from(0.0, earth + height, 0.0);
            // Towards somewhere in the air.
            const f64 reach = std::asin((air.top()) / std::max(earth + height, air.top()));
            const f64 down = height > 1e5 ? random.uniform(0.0, reach) : random.uniform(0.0, pi);
            const f64 around = random.uniform(0.0, 2.0 * pi);
            const dvec3 way(std::sin(down) * std::cos(around), -std::cos(down),
                            std::sin(down) * std::sin(around));
            const dvec3 to_sun = sun_at(random.uniform(-10.0, 90.0));
            const vec3 off = glm::abs(air.look(from, way, 1e9, to_sun, steps).light -
                                      air.look(from, way, 1e9, to_sun, 400).light);
            const f64 most = static_cast<f64>(std::max({off.x, off.y, off.z}));
            worst = std::max(worst, most);
            sum += most;
        }
        MESSAGE(steps, " steps: off by ", sum / rays, " on average, ", worst, " at most");
        if (steps == 20) { // what the shader takes
            CHECK(sum / rays < 0.0005);
            CHECK(worst < 0.008);
        }
    }
}

TEST_CASE("how much of the sun a ball leaves") {
    CHECK(sun_uncovered(0.02, 0.005, 0.01) == 1.0);
    CHECK(sun_uncovered(0.0, 0.005, 0.0051) == 0.0);
    CHECK(sun_uncovered(0.0, 0.005, 0.004) == doctest::Approx(1.0 - 0.64)); // a ring of it
    CHECK(sun_uncovered(0.5, 0.005, 0.5) == doctest::Approx(0.5).epsilon(0.01));
    // Against counting points of the sun's disc.
    Pcg32 random(5);
    for (int i = 0; i < 40; ++i) {
        const f64 sun = 0.005;
        const f64 ball = sun * std::pow(10.0, random.uniform(-0.7, 1.6));
        const f64 apart = random.uniform(std::max(ball - sun, 0.0), ball + sun);
        int seen = 0;
        int all = 0;
        constexpr int n = 200;
        for (int y = 0; y < n; ++y) {
            for (int x = 0; x < n; ++x) {
                const dvec2 p = (dvec2(x, y) + 0.5) / static_cast<f64>(n) * 2.0 - 1.0;
                if (glm::dot(p, p) < 1.0) {
                    ++all;
                    seen += glm::length(p * sun - dvec2(apart, 0.0)) > ball ? 1 : 0;
                }
            }
        }
        CAPTURE(ball / sun);
        CAPTURE(apart / sun);
        CHECK(std::abs(sun_uncovered(apart, sun, ball) - static_cast<f64>(seen) / all) < 0.01);
    }

    // The Moon before the sun, from the Earth and from beyond the Moon.
    const SpaceBall sun{.position = dvec3(1.5e11, 0.0, 0.0), .radius = 6.957e8};
    const SpaceBall moon{.position = dvec3(3.6e8, 0.0, 0.0), .radius = 1.7374e6};
    CHECK(sun_uncovered(dvec3(0.0), sun, moon) == 0.0);
    CHECK(sun_uncovered(dvec3(0.0, 4e6, 0.0), sun, moon) == 1.0);
    CHECK(sun_uncovered(dvec3(4e8, 0.0, 0.0), sun, moon) == 1.0);
    const SpaceBall balls[]{moon};
    CHECK(sun_uncovered(dvec3(0.0), {.sun = sun, .balls = balls}) == 0.0);
    CHECK(sun_uncovered(dvec3(0.0), {.balls = balls}) == 1.0); // no sun
}

TEST_CASE("rings: what the profile says is what the bands say") {
    const RingsDef def = two_rings();
    REQUIRE(def.validate());
    const RingProfile profile = make_ring_profile(def);
    REQUIRE(profile.texels.size() == 2 * RingProfile::size - 1);
    CHECK(profile.at(9e6).w == doctest::Approx(std::exp(-0.5)).epsilon(0.01));
    CHECK(profile.at(12.5e6).w == doctest::Approx(std::exp(-2.0)).epsilon(0.01));
    CHECK(profile.at(12.5e6).x == doctest::Approx(0.8));
    CHECK(profile.at(10.5e6).w == doctest::Approx(1.0));
    CHECK(profile.at(7.9e6).w == 1.0F);
    CHECK(profile.at(14.1e6).w == 1.0F);
    // Seen small: the light through all of them, on average.
    const f64 mean = (2.0 * std::exp(-0.5) + 1.0 + 3.0 * std::exp(-2.0)) / 6.0;
    CHECK(profile.at(11e6, 1e9).w == doctest::Approx(mean).epsilon(0.01));
}

TEST_CASE("definitions that make no sense are refused") {
    CHECK(AtmosphereDef{}.validate());
    CHECK_FALSE(AtmosphereDef{.height = 0.0F}.validate());
    CHECK_FALSE(AtmosphereDef{.mie_forward = 1.0F}.validate());
    CHECK_FALSE(RingsDef{}.validate());
    RingsDef backwards = two_rings();
    std::swap(backwards.bands.front(), backwards.bands.back());
    CHECK_FALSE(backwards.validate());
    CHECK(NebulaDef{}.validate());
    CHECK_FALSE(NebulaDef{.feature = 0.0F}.validate());
    CHECK_FALSE(NebulaDef{.stars = std::vector<NebulaStar>(9)}.validate());
    CHECK_FALSE(NebulaDef{.stars = {{.position = vec3(2.0F)}}}.validate());
    CHECK(PlumeDef{}.validate());
    CHECK_FALSE(PlumeDef{.nozzle = 0.0F}.validate());
    CHECK_FALSE(PlumeDef{.brightness = NAN}.validate());
}

TEST_CASE("what of space reaches the GPU") {
    const AtmosphereDef def;
    const RingsDef ringed = two_rings();
    const dvec3 planet(1e9, 0.0, 0.0);
    const SpaceBall balls[]{{.position = planet, .radius = earth},
                            {.position = planet + dvec3(0.0, 0.0, 6e7), .radius = 1.7e6},
                            {.position = planet + dvec3(6e7, 0.0, 0.0), .radius = 1.7e6},
                            {.position = planet - dvec3(6e7, 0.0, 0.0), .radius = 1.7e6}};
    const AtmosphereView air[]{{.def = &def, .position = planet, .radius = earth}};
    const RingsView rings[]{{.def = &ringed, .position = planet},
                            {.def = &ringed, .position = planet * 3.0}};
    FrameView view;
    view.camera.position = planet + dvec3(0.0, 3e7, 0.0);
    view.space = {.sun = {.position = planet + dvec3(1.5e11, 0.0, 0.0), .radius = 7e8},
                  .balls = balls,
                  .atmospheres = air,
                  .rings = rings};
    const SpaceChoice choice = choose_space(view);
    CHECK(choice.gpu.atmospheres == 1);
    CHECK(choice.gpu.rings == 2);
    // The planet's shadow is its air's.
    REQUIRE(choice.gpu.balls == 3);
    // Of the moons only the one towards the sun can darken its air.
    u32 shading = 0;
    for (u32 i = 0; i < 3; ++i) {
        if ((choice.gpu.atmosphere[0].shaded >> i & 1U) != 0) {
            ++shading;
            CHECK(choice.gpu.ball[i].x == 6e7F);
        }
    }
    CHECK(shading == 1);
    // Air and rings of the same planet are drawn at once, and the furthest things first.
    REQUIRE(choice.draws.size() == 2);
    CHECK(choice.draws[0].atmosphere == 0);
    CHECK(choice.draws[1].atmosphere == 1);
    CHECK(choice.draws[1].rings == choice.gpu.atmosphere[0].rings);
    CHECK(choice.draws[1].reach == 14e6);
    CHECK(choice.gpu.atmosphere[0].centre.y == -3e7F);

    // More than there is room for: the ones that look largest.
    std::vector<SpaceBall> many;
    for (int i = 1; i <= 40; ++i) {
        many.push_back(
            {.position = view.camera.position + dvec3(i * 1e8, 0.0, 0.0), .radius = 1e6});
    }
    view.space = {.balls = many};
    const SpaceChoice few = choose_space(view);
    REQUIRE(few.gpu.balls == max_space_balls);
    CHECK(few.gpu.ball[max_space_balls - 1].x == doctest::Approx(16e8));
    CHECK(few.gpu.sun.w == 0.0F); // at infinity
    CHECK(few.draws.empty());
}

TEST_CASE("the part of the picture that a ball covers") {
    const VkExtent2D extent{.width = 1600, .height = 900};
    Camera camera;
    camera.orientation = glm::angleAxis(0.7, glm::normalize(dvec3(0.3, 1.0, -0.2)));
    const auto pixel_of = [&](const dvec3& place) {
        const vec4 clip = camera.projection(1600.0F / 900.0F) * camera.view_rotation() *
                          vec4(vec3(place - camera.position), 1.0F);
        return clip.w > 0.0F ? std::optional(dvec2((clip.x / clip.w * 0.5F + 0.5F) * 1600.0F,
                                                   (clip.y / clip.w * 0.5F + 0.5F) * 900.0F))
                             : std::nullopt;
    };
    Pcg32 random(11);
    int inside = 0;
    f64 wasted = 0.0;
    int measured = 0;
    for (int i = 0; i < 400; ++i) {
        const auto any = [&] { return random.uniform(-1.0, 1.0); };
        const dvec3 centre = dvec3(any(), any(), any()) * 100.0;
        const f64 radius = random.uniform(1.0, 40.0);
        const auto part = covered_by(centre, radius, camera, extent);
        dvec2 low(1e9);
        dvec2 high(-1e9);
        for (int k = 0; k < 400; ++k) {
            const dvec3 way(any(), any(), any());
            const auto pixel = pixel_of(centre + radius * glm::normalize(way));
            if (!pixel || pixel->x < 0.0 || pixel->y < 0.0 || pixel->x >= 1600.0 ||
                pixel->y >= 900.0) {
                continue;
            }
            ++inside;
            low = glm::min(low, *pixel);
            high = glm::max(high, *pixel);
            const bool within = part && pixel->x >= part->offset.x && pixel->y >= part->offset.y &&
                                pixel->x <= part->offset.x + static_cast<f64>(part->extent.width) &&
                                pixel->y <= part->offset.y + static_cast<f64>(part->extent.height);
            REQUIRE(within);
        }
        if (part) {
            CHECK(part->offset.x + static_cast<i64>(part->extent.width) <= 1600);
            CHECK(part->offset.y + static_cast<i64>(part->extent.height) <= 900);
        }
        // One wholly in view has a rectangle that fits.
        if (part && high.x > low.x && low.x > 50.0 && low.y > 50.0 && high.x < 1550.0 &&
            high.y < 850.0 && glm::length(centre) > 1.5 * radius) {
            wasted += static_cast<f64>(part->extent.width) - (high.x - low.x);
            ++measured;
        }
    }
    CHECK(inside > 1000);
    REQUIRE(measured > 0);
    CHECK(wasted / measured < 40.0);
    CHECK_FALSE(covered_by(-100.0 * camera.forward(), 10.0, camera, extent));
    const auto all = covered_by(dvec3(1.0), 10.0, camera, extent);
    REQUIRE(all);
    CHECK(all->extent.width == 1600);
    CHECK(all->extent.height == 900);
}

TEST_CASE("a plume is wide in a vacuum, held together by air, and short at low throttle") {
    PlumeView view{.position = dvec3(1.0, 2.0, 3.0), .direction = dvec3(0.0, -2.0, 0.0)};
    const GpuPlume vacuum = make_plume(view, dvec3(1.0, 0.0, 3.0));
    CHECK(vacuum.mouth == vec4(0.0F, 2.0F, 0.0F, view.def.nozzle));
    CHECK(vacuum.along == vec4(0.0F, -1.0F, 0.0F, view.def.length));
    CHECK(vacuum.edge.w == view.def.spread);
    CHECK(vacuum.state.x == 0.0F); // no knots
    view.pressure = 1.0F;
    view.throttle = 0.25F;
    const GpuPlume ground = make_plume(view, dvec3(0.0));
    CHECK(ground.edge.w < 0.1F * vacuum.edge.w);
    CHECK(ground.state.x == view.def.knots);
    CHECK(ground.along.w == doctest::Approx(0.5F * view.def.length));
}

TEST_CASE("the shaders of what lies between things take what the C++ side gives them") {
    struct Expected {
        std::string_view shader;
        usize constants;
        usize bindings;
    };
    for (const Expected& expected :
         {Expected{"air", sizeof(AirConstants), 1}, Expected{"nebula", sizeof(NebulaConstants), 2},
          Expected{"nebula_bake", 8, 3}, Expected{"plume", sizeof(PlumeConstants), 1}}) {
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
        CHECK(reflection->bindings.size() == expected.bindings);
    }
}

namespace {

constexpr VkExtent2D picture{.width = 160, .height = 90};

/// Draws views' media over a picture of one colour, and reads it back.
class Easel {
public:
    explicit Easel(const rhi::Device& device, ShaderLibrary& shaders)
        : device_(device)
        , commands_(device)
        , graph_(device)
        , uploader_(device)
        , space_(device) {
        auto pass = MediaPass::create(device, shaders, format);
        REQUIRE_MESSAGE(pass.has_value(), (pass ? "" : pass.error().message));
        media_.emplace(std::move(*pass));
        auto pixels = rhi::Buffer::create(device, {.name = "Pixels",
                                                   .size = u64{picture.width} * picture.height * 16,
                                                   .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                   .memory = rhi::MemoryUsage::Readback});
        REQUIRE(pixels);
        pixels_ = std::move(*pixels);
        const VkDescriptorPoolSize sizes[]{
            {.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .descriptorCount = 32},
            {.type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .descriptorCount = 8}};
        auto sets = rhi::DescriptorPool::create(device, "Media test", 16, sizes);
        REQUIRE(sets);
        sets_ = std::move(*sets);
    }

    /// `depth`: of everything in the scene (0: nothing there); `behind`: its colour.
    std::vector<vec4> draw(const FrameView& view, f32 depth, const vec3& behind) {
        device_.wait_idle();
        sets_.reset();
        const auto ready = space_.prepare(view, picture, uploader_, deletions_, 0, frame_buffer_);
        REQUIRE_MESSAGE(ready.has_value(), (ready ? "" : ready.error().message));
        const VkCommandBuffer cmd = commands_.begin();
        uploader_.record(cmd, deletions_, 1);
        graph_.begin();
        media_->begin_frame(deletions_, 0);
        const GraphImage light =
            graph_.create_image({.name = "Light", .extent = picture, .format = format});
        const GraphImage scene = graph_.create_image({.name = "Depth",
                                                      .extent = picture,
                                                      .format = VK_FORMAT_D32_SFLOAT,
                                                      .aspect = VK_IMAGE_ASPECT_DEPTH_BIT});
        graph_.add_pass("Scene").color(light, vec4(behind, 1.0F)).depth(scene, depth);
        media_->add_to(graph_, light, scene, view, picture, space_);
        AccessState state;
        const GraphBuffer out = graph_.import_buffer("Pixels", state);
        graph_.add_pass("Copy")
            .uses(light, Use::CopySource)
            .uses(out, Use::CopyTarget)
            .record([&](const PassContext& pass) { copy_out(pass, light, pixels_, 0, picture); });
        graph_.finish(out, Use::HostRead);
        const auto done = graph_.execute(cmd, nullptr, deletions_, 0, &sets_);
        REQUIRE_MESSAGE(done.has_value(), (done ? "" : done.error().message));
        commands_.submit(cmd);
        device_.wait_idle();
        deletions_.flush();
        std::vector<vec4> found(usize{picture.width} * picture.height);
        std::memcpy(found.data(), pixels_.mapped().data(), found.size() * sizeof(vec4));
        return found;
    }

private:
    static constexpr VkFormat format = VK_FORMAT_R32G32B32A32_SFLOAT;
    const rhi::Device& device_;
    rhi::DeletionQueue deletions_;
    Commands commands_;
    RenderGraph graph_;
    rhi::StagingUploader uploader_;
    rhi::Buffer frame_buffer_;
    rhi::Buffer pixels_;
    rhi::DescriptorPool sets_;
    SpaceData space_;
    std::optional<MediaPass> media_;
};

dvec3 ray_through(const Camera& camera, u32 x, u32 y) {
    const f64 slope = std::tan(camera.vertical_fov * 0.5);
    const f64 across = (x + 0.5) / picture.width * 2.0 - 1.0;
    const f64 down = (y + 0.5) / picture.height * 2.0 - 1.0;
    return glm::normalize(camera.forward() +
                          camera.right() * (across * slope * picture.width / picture.height) -
                          camera.up() * (down * slope));
}

} // namespace

TEST_CASE("on the GPU: air as the CPU has it, rings, nebulae and plumes") {
    if (!std::filesystem::exists(executable_directory() / "shaders" / "air.spv")) {
        MESSAGE("Skipped: the shaders were not built (no slangc)");
        return;
    }
    auto device =
        rhi::Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    {
        auto shaders = ShaderLibrary::create(*device, {.hot_reload = false});
        REQUIRE(shaders);
        Easel easel(*device, *shaders);

        const AtmosphereDef def;
        const Air air(def, earth);
        const AtmosphereView airs[]{
            {.def = &def, .position = dvec3(0.0), .radius = earth, .smooth = true}};
        FrameView view;
        view.lighting.sun_direction = vec3(sun_at(25.0));
        view.lighting.sun_color = vec3(1.0F);
        view.space.atmospheres = airs;
        const dvec3 to_sun(glm::normalize(view.lighting.sun_direction));
        // Up from near the ground, and down from low orbit, before a scene that is flat across
        // the view and nowhere below the ground; and all of the planet from afar.
        for (const f64 height : {1000.0, 4e5, 3e7}) {
            CAPTURE(height);
            view.camera.position = dvec3(0.0, earth + height, 0.0);
            view.camera.orientation = height < 1e4
                                          ? glm::angleAxis(0.8, dvec3(1.0, 0.0, 0.0))
                                          : glm::angleAxis(-0.5 * pi, dvec3(1.0, 0.0, 0.0));
            const bool afar = height > 1e6;
            const f64 scene = afar ? 1e12 : height < 1e4 ? 40000.0 : height - 1000.0;
            // (Where there is no scene, stars go out in a bright sky.)
            const vec3 behind = afar ? vec3(0.0F) : vec3(0.5F, 0.25F, 0.125F);
            const auto found =
                easel.draw(view, afar ? 0.0F : static_cast<f32>(view.camera.near / scene), behind);
            f32 worst = 0.0F;
            f32 brightest = 0.0F;
            for (u32 y = 0; y < picture.height; y += 7) {
                for (u32 x = 0; x < picture.width; x += 7) {
                    const dvec3 ray = ray_through(view.camera, x, y);
                    const f64 away = scene / glm::dot(ray, view.camera.forward());
                    const Air::Seen seen = air.look(view.camera.position, ray, away, to_sun);
                    const vec3 expected = seen.light + seen.through * behind;
                    brightest = std::max(brightest, seen.light.z);
                    const vec3 off = glm::abs(vec3(found[usize{y} * picture.width + x]) - expected);
                    worst = std::max({worst, off.x, off.y, off.z});
                }
            }
            MESSAGE("from ", height, " m: off by at most ", worst);
            CHECK(worst < 0.001F);
            CHECK(brightest > 0.01F); // there was air to see
        }

        // Rings seen from above, sun overhead: brighter than nothing where they are, and what
        // is behind shows through them as much as their depth says.
        const RingsDef ringed = two_rings();
        const RingsView rings[]{{.def = &ringed, .position = dvec3(0.0)}};
        view.space = {.rings = rings};
        view.lighting.sun_direction = vec3(0.0F, 1.0F, 0.0F);
        view.camera.orientation = glm::angleAxis(-0.5 * pi, dvec3(1.0, 0.0, 0.0));
        view.camera.position = dvec3(9e6, 1e5, 0.0);
        const usize middle = usize{picture.height / 2} * picture.width + picture.width / 2;
        const f32 dark = easel.draw(view, 0.0F, vec3(0.0F))[middle].x;
        const f32 light = easel.draw(view, 0.0F, vec3(1.0F))[middle].x;
        CHECK(dark > 0.05F);
        CHECK(light - dark == doctest::Approx(std::exp(-0.5)).epsilon(0.01));
        view.camera.position = dvec3(10.5e6, 1e5, 0.0); // the gap
        CHECK(easel.draw(view, 0.0F, vec3(1.0F))[middle].x == 1.0F);
        // A moon before the sun darkens them.
        view.camera.position = dvec3(9e6, 1e5, 0.0);
        const SpaceBall moon[]{{.position = dvec3(9e6, 1e7, 0.0), .radius = 5e5}};
        view.space.balls = moon;
        CHECK(easel.draw(view, 0.0F, vec3(0.0F))[middle].x == 0.0F);

        // A nebula shines, stops some of what is behind, and all of it is finite. Outside it
        // and before things nearer than it nothing changes.
        const NebulaDef cloud{.stars = {{.color = vec3(1.0F), .brightness = 4.0F}}};
        const NebulaView nebulae[]{{.def = &cloud, .radius = 1e17}};
        view.space = {.nebulae = nebulae};
        view.camera.orientation = dquat(1.0, 0.0, 0.0, 0.0);
        view.camera.position = dvec3(0.0, 0.0, 2.5e17);
        const auto nebula = easel.draw(view, 0.0F, vec3(0.0F));
        const auto before = easel.draw(view, 0.0F, vec3(1.0F));
        f32 brightest = 0.0F;
        f32 stopped = 0.0F;
        bool finite = true;
        for (usize i = 0; i < nebula.size(); ++i) {
            brightest = std::max(brightest, nebula[i].x);
            stopped = std::max(stopped, 1.0F - (before[i].z - nebula[i].z));
            finite = finite && std::isfinite(glm::dot(vec3(nebula[i]), vec3(1.0F)));
        }
        CHECK(finite);
        CHECK(brightest > 0.1F);
        CHECK(brightest < 20.0F);
        CHECK(stopped > 0.3F);
        CHECK(vec3(before[0]) == vec3(1.0F));
        CHECK(vec3(easel.draw(view, 0.001F, vec3(1.0F))[middle]) == vec3(1.0F));

        // A plume adds light where it is, unless something is before it.
        const PlumeView plumes[]{
            {.position = dvec3(-5.0, 0.0, -20.0), .direction = dvec3(1.0, 0.0, 0.0)}};
        view.space = {.plumes = plumes};
        view.camera.position = dvec3(0.0);
        const auto plume = easel.draw(view, 0.0F, vec3(0.25F));
        CHECK(plume[middle].x > 0.3F);
        CHECK(plume[0].x == 0.25F);
        const auto hidden = easel.draw(view, static_cast<f32>(view.camera.near / 5.0), vec3(0.25F));
        CHECK(hidden[middle].x == 0.25F);
    }
    CHECK(device->validation_counts().errors == 0);
    CHECK(device->validation_counts().warnings == 0);
}
