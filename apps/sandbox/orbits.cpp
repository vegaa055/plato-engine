#include "orbits.hpp"

#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/sim/rails.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string>
#include <vector>

#include "scene.hpp"
#include <imgui.h>

namespace sandbox {

namespace {

constexpr vec4 orbit_color{0.45F, 0.6F, 0.85F, 0.5F};
constexpr vec4 sphere_color{0.45F, 0.6F, 0.85F, 0.18F};
constexpr vec4 stable_color{0.4F, 0.95F, 0.5F, 0.9F};
constexpr vec4 unstable_color{1.0F, 0.55F, 0.35F, 0.9F};
constexpr vec3 path_color{1.0F, 0.8F, 0.3F};      // about the body it is drawn from
constexpr vec3 visiting_color{0.4F, 0.95F, 1.0F}; // about another, on the way past
constexpr vec4 impact_color{1.0F, 0.25F, 0.2F, 1.0F};

std::string name_of(const ecs::Registry& registry, ecs::Entity entity) {
    const auto* name = registry.valid(entity) ? registry.try_get<ecs::Name>(entity) : nullptr;
    return name != nullptr ? name->value : std::string("unnamed");
}

/// An orbit's ellipse, about the origin of the frame its entity is in.
void draw_orbit(render::DebugDraw& draw, const sim::StateVector& now, f64 gm,
                const ecs::Transform& pose) {
    const sim::Conic conic(now, gm);
    if (!conic.closed()) {
        return;
    }
    std::array<dvec3, 128> points{};
    for (usize i = 0; i < points.size(); ++i) {
        const f64 anomaly =
            conic.anomaly_per_orbit() * static_cast<f64>(i) / static_cast<f64>(points.size());
        points[i] = ecs::transform_point(pose, conic.at_anomaly(anomaly).state.position);
    }
    draw.polyline(points, orbit_color, true);
}

/// A coasting craft's path from `now` on, from `shown_at`, where the craft is drawn.
void draw_path(render::DebugDraw& draw, const sim::Celestials& celestials,
               const sim::ConicPath& path, const RenderFrame& render_frame, f64 now,
               const dvec3& shown_at) {
    const sim::CelestialSystem& system = celestials.system;
    // Seen from the camera's body, if it is one of this family; else from the root.
    i32 seen_from = system.root_of(path.segments.front().body);
    if (const i32 camera = celestials.find(render_frame.frame);
        camera >= 0 && system.root_of(camera) == seen_from) {
        seen_from = camera;
    }
    const ecs::Transform pose = render_frame.frames.pose(
        celestials.entities[static_cast<usize>(seen_from)], render_frame.frame);

    const f64 span = std::max(path.end() - now, 1e-9);
    dvec3 previous = shown_at;
    f64 previous_time = now;
    for (const sim::ConicSegment& segment : path.segments) {
        if (segment.end <= now) {
            continue;
        }
        const vec3 color = segment.body == seen_from ? path_color : visiting_color;
        const auto faded = [&](f64 time) { // fainter further ahead
            return vec4(color, static_cast<f32>(1.0 - 0.75 * (time - now) / span));
        };
        const sim::Conic& conic = segment.orbit;
        const f64 from = conic.anomaly_at(std::max(segment.start, now) - segment.start);
        f64 to = conic.anomaly_at(segment.end - segment.start);
        if (segment.body == seen_from) { // round and round the same ellipse: once will do
            to = std::min(to, from + conic.anomaly_per_orbit());
        }
        const f64 turned = (to - from) * std::sqrt(std::abs(conic.inverse_semi_major_axis()));
        const u32 count = static_cast<u32>(std::clamp(turned / 0.05, 16.0, 1024.0));
        for (u32 i = 1; i <= count; ++i) {
            const sim::Conic::Point point = conic.at_anomaly(from + (to - from) * i / count);
            const f64 time = segment.start + point.time;
            const dvec3 at = ecs::transform_point(
                pose, system.convert(point.state, segment.body, seen_from, time).position);
            draw.line(previous, at, faded(previous_time), faded(time));
            previous = at;
            previous_time = time;
        }
    }
    if (path.impacts()) {
        draw.sphere(previous, 1.5, impact_color, 16);
    }
}

void draw_orbits(ecs::World& world, const ecs::SystemContext& context) {
    const DebugView& view = world.resources().get<DebugView>();
    if (!view.enabled || !view.orbits) {
        return;
    }
    const ecs::Registry& registry = world.registry();
    const RenderFrame& render_frame = world.resources().get<RenderFrame>();
    const sim::Celestials& celestials = world.resources().get<sim::Celestials>();
    render::DebugDraw& draw = world.resources().get<render::DebugDraw>();
    const auto shown = [&](ecs::Entity entity) {
        return render_frame
            .place(registry, entity,
                   ecs::interpolated_world_transform(registry, entity, context.alpha))
            .position;
    };

    for (auto [entity, orbit, transform] :
         registry.view<sim::Orbit, ecs::WorldTransform>().each()) {
        const f64 gm = sim::orbit_gm(registry, entity);
        if (!(gm > 0.0)) {
            continue;
        }
        const ecs::Transform pose = render_frame.pose_of(registry, entity);
        const sim::StateVector now = state_of(orbit.elements, gm, context.time - orbit.epoch);
        draw_orbit(draw, now, gm, pose);

        const i32 index = celestials.find(entity);
        if (index < 0 || celestials.system.body(index).parent < 0) {
            continue;
        }
        const sim::CelestialBody& body = celestials.system.body(index);
        const f64 primary_gm = celestials.system.body(body.parent).gm;
        draw.sphere(shown(entity), body.extent, sphere_color, 48);
        const auto points = sim::lagrange_points(now, primary_gm, body.gm);
        const f64 size = 0.01 * glm::length(now.position);
        for (usize i = 0; i < points.size(); ++i) {
            const bool stable = i >= 3 && sim::triangular_points_stable(primary_gm, body.gm);
            draw.sphere(ecs::transform_point(pose, points[i].position), size,
                        stable ? stable_color : unstable_color, 12);
        }
    }
    for (auto [entity, run, transform] :
         registry.view<sim::CoastRun, ecs::WorldTransform>().each()) {
        if (run.error.empty() && !run.landed && !run.path.empty()) {
            draw_path(draw, celestials, run.path, render_frame, context.time, shown(entity));
        }
    }
}

std::string meeting(const ecs::Registry& registry, const sim::Celestials& celestials,
                    const sim::ConicSegment& segment, f64 time) {
    const auto named = [&](i32 body) {
        return name_of(registry, celestials.entities[static_cast<usize>(body)]);
    };
    const f64 left = segment.end - time;
    switch (segment.ending) {
    case sim::SegmentEnd::Enters:
        return std::format("{:6.1f} s  enters the {}'s sphere", left, named(segment.next));
    case sim::SegmentEnd::Leaves:
        return std::format("{:6.1f} s  leaves it for the {}", left, named(segment.next));
    case sim::SegmentEnd::Impact:
        return std::format("{:6.1f} s  hits the {}", left, named(segment.body));
    case sim::SegmentEnd::Open: break;
    }
    return std::format("{:6.1f} s  (looked no further)", left);
}

void coast_ui(const ecs::Registry& registry, const sim::Celestials& celestials, ecs::Entity entity,
              sim::Coast& coast, f64 time) {
    const auto* run = registry.try_get<sim::CoastRun>(entity);
    ImGui::SeparatorText(name_of(registry, entity).c_str());
    if (run == nullptr) {
        return;
    }
    if (!run->error.empty()) {
        ImGui::TextColored(ImVec4(1.0F, 0.4F, 0.4F, 1.0F), "%s", run->error.c_str());
        return;
    }
    const sim::ConicSegment& segment = run->path.at(time);
    const sim::CelestialBody& body = celestials.system.body(segment.body);
    const std::string about =
        name_of(registry, celestials.entities[static_cast<usize>(segment.body)]);
    const dvec3& position = registry.get<ecs::Transform>(entity).position;
    if (run->landed) {
        ImGui::Text("down on the %s", about.c_str());
    } else {
        ImGui::Text("about the %s: %.1f m up, %.2f m/s", about.c_str(),
                    glm::length(position) - body.radius, glm::length(coast.velocity));
        const sim::Conic& orbit = segment.orbit;
        if (orbit.closed()) {
            ImGui::Text("e %.4f, %.1f to %.1f m up, period %.1f s", orbit.eccentricity(),
                        orbit.periapsis() - body.radius, orbit.apoapsis() - body.radius,
                        orbit.period());
        } else {
            ImGui::Text("e %.4f, periapsis %.1f m up, passing", orbit.eccentricity(),
                        orbit.periapsis() - body.radius);
        }
        usize shown = 0;
        for (const sim::ConicSegment& each : run->path.segments) {
            if (shown++ == 4) {
                break;
            }
            ImGui::TextDisabled("%s", meeting(registry, celestials, each, time).c_str());
        }
    }

    // Burns: a push along or across the way it is going.
    static f64 push = 0.5;
    constexpr f64 least = 0.01;
    constexpr f64 most = 20.0;
    ImGui::SetNextItemWidth(120.0F);
    ImGui::SliderScalar("m/s", ImGuiDataType_Double, &push, &least, &most, "%.2f",
                        ImGuiSliderFlags_Logarithmic);
    const f64 speed = glm::length(coast.velocity);
    const dvec3 up = glm::normalize(position);
    const dvec3 forward = speed > 0.0 ? coast.velocity / speed : up;
    ImGui::SameLine();
    if (ImGui::Button("forward")) {
        coast.velocity += forward * push;
    }
    ImGui::SameLine();
    if (ImGui::Button("back")) {
        coast.velocity -= forward * push;
    }
    ImGui::SameLine();
    if (ImGui::Button("up")) {
        coast.velocity += up * push;
    }
    ImGui::SameLine();
    if (ImGui::Button("down")) {
        coast.velocity -= up * push;
    }
}

} // namespace

void add_orbit_drawing(ecs::Schedule& schedule) {
    schedule.add(ecs::Phase::Extract, "Orbit drawing", draw_orbits,
                 ecs::Access()
                     .read_resource<DebugView, RenderFrame, sim::Celestials>()
                     .read<sim::Orbit, sim::CoastRun, sim::GravitySource, ecs::Hierarchy,
                           ecs::FrameOrigin, ecs::WorldTransform, ecs::PreviousWorldTransform>()
                     .write_resource<render::DebugDraw>());
}

void orbits_ui(ecs::World& world, f64 time) {
    ecs::Registry& registry = world.registry();
    const auto orbits = registry.view<sim::Orbit>();
    const auto coasts = registry.view<sim::Coast, ecs::Transform>();
    if ((orbits.empty() && coasts.begin() == coasts.end()) || !ImGui::CollapsingHeader("Orbits")) {
        return;
    }
    const sim::Celestials& celestials = world.resources().get<sim::Celestials>();
    for (const ecs::Entity entity : coasts) {
        ImGui::PushID(static_cast<int>(entt::to_integral(entity)));
        coast_ui(registry, celestials, entity, registry.get<sim::Coast>(entity), time);
        ImGui::PopID();
    }
    ImGui::SeparatorText("on rails");
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("orbits", 5, flags)) {
        return;
    }
    ImGui::TableSetupColumn("body");
    ImGui::TableSetupColumn("a (m)");
    ImGui::TableSetupColumn("e");
    ImGui::TableSetupColumn("period (s)");
    ImGui::TableSetupColumn("sphere (m)");
    ImGui::TableHeadersRow();
    const auto cell = [](const std::string& text) {
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(text.c_str());
    };
    for (auto [entity, orbit] : orbits.each()) {
        const f64 gm = sim::orbit_gm(registry, entity);
        const i32 index = celestials.find(entity);
        ImGui::TableNextRow();
        cell(name_of(registry, entity));
        cell(std::format("{:.4g}", orbit.elements.semi_major_axis));
        cell(std::format("{:.3g}", orbit.elements.eccentricity));
        cell(gm > 0.0 && orbit.elements.eccentricity < 1.0
                 ? std::format("{:.1f}",
                               plato::tau / sim::mean_motion(orbit.elements.semi_major_axis, gm))
                 : std::string("-"));
        cell(index >= 0 ? std::format("{:.1f}", celestials.system.body(index).extent)
                        : std::string("-"));
    }
    ImGui::EndTable();
}

} // namespace sandbox
