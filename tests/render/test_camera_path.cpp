// Camera paths: smooth over 15 powers of ten, and steady on the screen all the way.
#include <plato/render/camera.hpp>
#include <plato/render/camera_path.hpp>
#include <plato/render/mesh.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "mesh_pass.hpp" // engine/render/src: internal to plato::render

using namespace plato;
using namespace plato::render;

namespace {

/// Where mesh.slang puts a vertex, from the camera: the same sums in the same order.
vec3 world_of(const GpuInstance& gpu, const vec3& p) {
    const vec3 about_middle(glm::dot(vec3(gpu.world_x), p), glm::dot(vec3(gpu.world_y), p),
                            glm::dot(vec3(gpu.world_z), p));
    const vec3 middle(gpu.world_x.w, gpu.world_y.w, gpu.world_z.w);
    const vec3 middle_low(gpu.normal_x.w, gpu.normal_y.w, gpu.normal_z.w);
    return (about_middle + middle) + middle_low;
}

} // namespace

TEST_CASE("smooth_curve goes through its points without a corner or an overshoot") {
    const std::array<f64, 5> times{0.0, 4.0, 5.0, 9.0, 12.0};
    const std::array<f64, 5> values{-2.0, -2.0, 3.0, 20.0, 20.0};
    for (usize i = 0; i < times.size(); ++i) {
        CHECK(smooth_curve(times, values, times[i]) == doctest::Approx(values[i]));
    }
    CHECK(smooth_curve(times, values, -1.0) == -2.0);
    CHECK(smooth_curve(times, values, 99.0) == 20.0);
    CHECK(smooth_curve(times, values, 2.0) == doctest::Approx(-2.0)); // flat stays flat

    constexpr f64 h = 1e-3;
    f64 slope_before = 0.0;
    for (f64 t = 0.0; t < 12.0; t += h) {
        const f64 slope = (smooth_curve(times, values, t + h) - smooth_curve(times, values, t)) / h;
        CHECK(slope > -1e-9);                         // rising points: never back
        CHECK(std::abs(slope - slope_before) < 0.05); // no corner
        slope_before = slope;
    }
    CHECK(slope_before < 0.05); // level at the end
}

TEST_CASE("between two views what is looked at moves as the distance grows to the step") {
    const ZoomView ship{.target = dvec3(6.7e6, 0.0, 0.0), .distance = 10.0};
    const ZoomView planet{.target = dvec3(0.0),
                          .orientation = glm::angleAxis(1.0, dvec3(0.0, 1.0, 0.0)),
                          .distance = 6e7};
    const ZoomView start = zoom_between(ship, planet, 10.0, 0.0);
    const ZoomView end = zoom_between(ship, planet, 6e7, 1.0);
    CHECK(glm::length(start.eye() - ship.eye()) == 0.0);
    CHECK(glm::length(end.eye() - planet.eye()) < 1e-6);
    for (f64 distance = 10.0; distance < 6e7; distance *= 1.1) {
        const ZoomView view = zoom_between(ship, planet, distance, 0.5);
        // The ship stays near the middle of the picture until it is a speck.
        const f64 aside = glm::length(view.target - ship.target) / distance;
        CHECK(aside < (distance < 1e4 ? 1e-3 : 0.25));
    }
    // The same distance: by the turn.
    CHECK(zoom_share(5.0, 5.0, 5.0, 0.25) == 0.25);
}

TEST_CASE("from a cockpit to the solar system nothing jitters") {
    // Views in the Earth's axes, the Earth in the middle; the path of the sandbox's tour.
    struct Stop {
        f64 at;
        ZoomView view;
    };
    const auto facing = [](f64 heading, f64 pitch) {
        return glm::angleAxis(glm::radians(-heading), dvec3(0.0, 1.0, 0.0)) *
               glm::angleAxis(glm::radians(pitch), dvec3(1.0, 0.0, 0.0));
    };
    const dvec3 ship(4.35e6, 0.0, -5.19e6);
    const dvec3 sun(1.47e11, 1e3, 2e7);
    const std::vector<Stop> stops{
        {.at = 0.0, .view = {ship, facing(0, -12), 0.9}},
        {.at = 4.0, .view = {ship, facing(0, -12), 0.9}},
        {.at = 11.0, .view = {ship, facing(-28, -14), 28.0}},
        {.at = 18.0, .view = {ship, facing(-28, -16), 6000.0}},
        {.at = 27.0, .view = {dvec3(0.0), facing(215, -24), 5e7}},
        {.at = 34.0, .view = {dvec3(0.0), facing(220, -35), 1.6e9}},
        {.at = 41.0, .view = {sun, facing(230, -48), 9e11}},
        {.at = 48.0, .view = {sun, facing(240, -52), 1.5e13}},
    };
    std::vector<f64> times;
    std::vector<f64> scales;
    for (const Stop& stop : stops) {
        times.push_back(stop.at);
        scales.push_back(std::log(stop.view.distance));
    }
    // As the app does it: measured from the middle of the nearer stop's frame.
    const auto view_at = [&](f64 time, dvec3& origin) {
        usize i = 0;
        while (i + 2 < stops.size() && time >= stops[i + 1].at) {
            ++i;
        }
        ZoomView from = stops[i].view;
        ZoomView to = stops[i + 1].view;
        const f64 distance = std::exp(smooth_curve(times, scales, time));
        const f64 part = (time - stops[i].at) / (stops[i + 1].at - stops[i].at);
        const f64 turn = part * part * (3.0 - 2.0 * part);
        origin =
            zoom_share(from.distance, to.distance, distance, turn) < 0.5 ? from.target : to.target;
        from.target -= origin;
        to.target -= origin;
        return zoom_between(from, to, distance, turn);
    };
    struct Thing {
        dvec3 middle;
        f64 size; ///< across, or the length of a part of the ship
    };
    const std::array things{Thing{ship, 0.006}, Thing{ship, 9.0}, Thing{dvec3(0.0), 1.274e7},
                            Thing{sun, 1.39e9}};
    const std::array<vec3, 4> corners{vec3(0.0F, 0.5F, 0.0F), vec3(0.3F, -0.3F, 0.264575F),
                                      vec3(-0.5F, 0.0F, 0.0F), vec3(0.0F, 0.0F, 0.5F)};
    constexpr f64 lines = 540.0 / 0.57735026919; // pixels a radian, 1080 lines at 60 degrees

    f64 worst_error = 0.0; // of a vertex on the screen, px
    f64 worst_jump = 0.0;  // of the camera's pace, in distances per frame and frame
    std::array<ZoomView, 2> before{};
    std::array<dvec3, 2> origin_before{};
    u32 seen = 0;
    for (u32 frame = 0; frame <= 48 * 60; ++frame) {
        dvec3 origin{0.0};
        const ZoomView view = view_at(frame / 60.0, origin);
        if (frame >= 2) {
            const auto step = [](const ZoomView& a, const dvec3& a_origin, const ZoomView& b,
                                 const dvec3& b_origin) {
                return (b.eye() - a.eye()) + (b_origin - a_origin);
            };
            const dvec3 change = step(before[1], origin_before[1], view, origin) -
                                 step(before[0], origin_before[0], before[1], origin_before[1]);
            worst_jump = std::max(worst_jump, glm::length(change) / view.distance);
        }
        before = {before[1], view};
        origin_before = {origin_before[1], origin};

        Camera camera;
        camera.position = view.eye();
        camera.orientation = view.orientation;
        for (const Thing& thing : things) {
            const MeshInstance instance{.position = thing.middle - origin,
                                        .scale = dvec3(thing.size)};
            const GpuInstance gpu = make_instance(instance, camera);
            for (const vec3& corner : corners) {
                const dvec3 exact =
                    (instance.position - camera.position) + thing.size * dvec3(corner);
                const dvec3 seen_at = glm::inverse(view.orientation) * exact;
                if (-seen_at.z < std::abs(seen_at.x) || -seen_at.z < std::abs(seen_at.y)) {
                    continue; // out of the picture
                }
                ++seen;
                const f64 error = glm::length(dvec3(world_of(gpu, corner)) - exact);
                worst_error = std::max(worst_error, error / glm::length(exact) * lines);
            }
        }
    }
    CAPTURE(worst_error);
    CAPTURE(worst_jump);
    CHECK(seen > 10'000);
    CHECK(worst_error < 0.001);
    CHECK(worst_jump < 0.001);
}
