#include "orbit_lab.hpp"

#include <plato/core/log.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/gravity.hpp>
#include <plato/sim/nbody.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <span>

#include "scene.hpp"
#include <imgui.h>

namespace sandbox {

namespace {

constexpr f64 two_pi = 2.0 * std::numbers::pi;
/// A lane never takes more steps than this in one tick (a lab sped far up): the rest of
/// the time is dropped, not owed.
constexpr u32 max_steps_per_tick = 10'000;
/// Orbits a trail keeps.
constexpr usize trail_orbits = 8;

dquat tilt_rotation(f64 tilt) {
    return glm::angleAxis(tilt, dvec3(1.0, 0.0, 0.0));
}

bool finite(const dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

/// A lane's run from periapsis, with its integrator; or its error.
OrbitRun start_run(const OrbitLab& lab, const OrbitLane& lane) {
    OrbitRun run;
    run.lab = lab;
    run.tilt = lane.tilt;
    auto integrator = sim::Integrator::create(*lane.integrator);
    if (!integrator) {
        run.error = std::format("{}: {}", lane.integrator.name, integrator.error().message);
        return run;
    }
    run.integrator = std::move(*integrator);
    const f64 gm = lab.gm();
    const f64 periapsis = lab.semi_major_axis * (1.0 - lab.eccentricity);
    const f64 speed = std::sqrt(gm * (1.0 + lab.eccentricity) / periapsis); // vis-viva
    const dquat tilt = tilt_rotation(lane.tilt);
    run.state.resize(1);
    run.state.position[0] = tilt * dvec3(periapsis, 0.0, 0.0);
    run.state.velocity[0] = tilt * dvec3(0.0, 0.0, -speed);
    run.start_energy = sim::orbital_energy(run.state.position[0], run.state.velocity[0], gm);
    run.trail = render::Trail(std::min<usize>(lab.steps_per_orbit * trail_orbits + 1, 8192));
    run.trail.add(run.state.position[0]);
    return run;
}

void orbit_lab(ecs::World& world, const ecs::SystemContext& context) {
    ecs::Registry& registry = world.registry();
    const SceneServices* services = world.resources().find<SceneServices>();
    for (auto [entity, lane] : registry.view<OrbitLane>().each()) {
        const ecs::Entity parent = ecs::parent_of(registry, entity);
        const OrbitLab* lab =
            parent == ecs::null_entity ? nullptr : registry.try_get<OrbitLab>(parent);
        if (lab == nullptr || !registry.all_of<ecs::FrameOrigin>(parent)) {
            continue; // a lane outside a lab, or a lab that is not a frame: nothing to fly
        }
        OrbitRun* run = registry.try_get<OrbitRun>(entity);
        if (!lane.integrator.handle.valid() && services != nullptr && services->assets != nullptr &&
            run == nullptr) {
            // Once, on this thread: a lane starts on the tick it is first seen.
            if (auto resolved = lane.integrator.resolve_now(*services->assets); !resolved) {
                PLATO_LOG_ERROR("Orbit lab: {}", resolved.error());
                context.commands().emplace<OrbitRun>(entity,
                                                     OrbitRun{.error = resolved.error().message});
                continue;
            }
        }
        if (!lane.integrator.ready()) {
            continue;
        }
        const bool reloaded = lane.integrator.take_update();
        if (run == nullptr) {
            context.commands().emplace<OrbitRun>(entity, start_run(*lab, lane));
            continue; // it starts next tick
        }
        if (reloaded || run->lab != *lab || run->tilt != lane.tilt) {
            *run = start_run(*lab, lane);
        }
        if (!run->error.empty()) {
            continue;
        }

        const f64 gm = lab->gm();
        const auto gravity = [gm](f64, std::span<const dvec3> x, std::span<const dvec3>,
                                  std::span<dvec3> a) {
            for (usize i = 0; i < x.size(); ++i) {
                const f64 r = glm::length(x[i]);
                a[i] = x[i] * (-gm / (r * r * r));
            }
        };
        const f64 step = lab->period / static_cast<f64>(lab->steps_per_orbit);
        run->pending += context.dt;
        u32 steps = 0;
        while (run->pending >= step && steps < max_steps_per_tick) {
            run->integrator.advance(run->state, step, gravity);
            run->pending -= step;
            ++steps;
            const dvec3& x = run->state.position[0];
            const dvec3& v = run->state.velocity[0];
            if (!finite(x) || !finite(v)) {
                run->error = "the body flew off (not a finite state any more)";
                break;
            }
            run->trail.add(x);
            run->energy_error = std::abs(sim::orbital_energy(x, v, gm) / run->start_energy - 1.0);
            run->worst_energy_error = std::max(run->worst_energy_error, run->energy_error);
        }
        if (steps == max_steps_per_tick) {
            run->pending = 0.0;
        }
        if (auto* transform = registry.try_get<ecs::Transform>(entity)) {
            transform->position = run->state.position[0];
        }
    }
}

void draw_orbit_lab(ecs::World& world, const ecs::SystemContext& /*context*/) {
    const DebugView& view = world.resources().get<DebugView>();
    if (!view.enabled || !view.trails) {
        return;
    }
    const ecs::Registry& registry = world.registry();
    const RenderFrame& render_frame = world.resources().get<RenderFrame>();
    render::DebugDraw& draw = world.resources().get<render::DebugDraw>();
    for (auto [entity, lane, run] : registry.view<OrbitLane, OrbitRun>().each()) {
        if (!run.error.empty()) {
            continue;
        }
        // The lane's positions are in the lab's frame: this puts them in the render frame.
        const ecs::Transform pose = render_frame.pose_of(registry, entity);
        const vec4 color(lane.color, 1.0F);
        draw.trail(run.trail, color, pose.rotation, pose.position);

        // The exact ellipse, by eccentric anomaly: x = a (cos E - e), z = -b sin E.
        const f64 a = run.lab.semi_major_axis;
        const f64 e = run.lab.eccentricity;
        const f64 b = a * std::sqrt(1.0 - e * e);
        const dquat turn = pose.rotation * tilt_rotation(run.tilt);
        std::array<dvec3, 128> ellipse{};
        for (usize i = 0; i < ellipse.size(); ++i) {
            const f64 anomaly = two_pi * static_cast<f64>(i) / static_cast<f64>(ellipse.size());
            ellipse[i] = pose.position +
                         turn * dvec3(a * (std::cos(anomaly) - e), 0.0, -b * std::sin(anomaly));
        }
        draw.polyline(ellipse, vec4(lane.color * 0.6F, 0.45F), true);
    }
}

} // namespace

f64 OrbitLab::gm() const noexcept {
    return two_pi * two_pi * semi_major_axis * semi_major_axis * semi_major_axis /
           (period * period);
}

Result<> OrbitLab::validate() const {
    if (!(period > 0.0) || !std::isfinite(period) || !(semi_major_axis > 0.0) ||
        !std::isfinite(semi_major_axis)) {
        return fail(ErrorCode::InvalidData, "period and semi_major_axis must be above 0");
    }
    if (!(eccentricity >= 0.0 && eccentricity <= 0.99)) {
        return fail(ErrorCode::InvalidData, "eccentricity must be 0 to 0.99, not {}", eccentricity);
    }
    if (steps_per_orbit < 4 || steps_per_orbit > 100'000) {
        return fail(ErrorCode::InvalidData, "steps_per_orbit must be 4 to 100 000, not {}",
                    steps_per_orbit);
    }
    return {};
}

Result<> OrbitLane::validate() const {
    if (!std::isfinite(tilt)) {
        return fail(ErrorCode::InvalidData, "tilt must be finite");
    }
    return {};
}

Result<> register_orbit_lab_types(reflect::TypeRegistry& types) {
    for (auto added :
         {types.add<OrbitLab>("sandbox.OrbitLab"), types.add<OrbitLane>("sandbox.OrbitLane")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

Result<> add_orbit_lab_components(ecs::ComponentTypes& components) {
    if (auto added = components.add<OrbitLab>(); !added) {
        return added;
    }
    return components.add<OrbitLane>();
}

void add_orbit_lab_systems(ecs::Schedule& schedule, bool rendering) {
    using ecs::Access;
    // Resolving an integrator reads its asset through the registry, which is thread-safe.
    schedule.add(ecs::Phase::Sim, "Orbit lab", orbit_lab,
                 Access()
                     .read_resource<SceneServices>()
                     .read<OrbitLab, ecs::Hierarchy, ecs::FrameOrigin>()
                     .write<OrbitLane, OrbitRun, ecs::Transform>());
    if (rendering) {
        schedule.add(ecs::Phase::Extract, "Orbit lab drawing", draw_orbit_lab,
                     Access()
                         .read_resource<DebugView, RenderFrame>()
                         .read<OrbitLane, OrbitRun, ecs::Hierarchy, ecs::FrameOrigin>()
                         .write_resource<render::DebugDraw>());
    }
}

void orbit_lab_ui(ecs::World& world) {
    ecs::Registry& registry = world.registry();
    const auto labs = registry.view<OrbitLab>();
    if (labs.empty() || !ImGui::CollapsingHeader("Orbit lab")) {
        return;
    }
    const ecs::Entity lab_entity = labs.front();
    OrbitLab& lab = registry.get<OrbitLab>(lab_entity);
    ImGui::TextDisabled("One orbit; each lane its own integrator, one step");

    // Edits restart the lanes ("Orbit lab" sees the lab differ from what they started on).
    int steps = static_cast<int>(lab.steps_per_orbit);
    if (ImGui::SliderInt("steps per orbit", &steps, 8, 1024, "%d", ImGuiSliderFlags_Logarithmic)) {
        lab.steps_per_orbit = static_cast<u32>(std::clamp(steps, 4, 100'000));
    }
    constexpr f64 min_e = 0.0;
    constexpr f64 max_e = 0.95;
    ImGui::SliderScalar("eccentricity", ImGuiDataType_Double, &lab.eccentricity, &min_e, &max_e,
                        "%.2f");
    if (ImGui::Button("restart")) {
        registry.clear<OrbitRun>();
    }
    ImGui::SameLine();
    const f64 step = lab.period / static_cast<f64>(lab.steps_per_orbit);
    f64 orbits = 0.0;
    for (const ecs::Entity lane : ecs::children(registry, lab_entity)) {
        if (const auto* run = registry.try_get<OrbitRun>(lane); run != nullptr) {
            orbits = std::max(orbits, run->state.time / run->lab.period);
        }
    }
    ImGui::Text("step %.3g s; %.1f orbits of %.3g s", step, orbits, lab.period);

    constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit;
    if (!ImGui::BeginTable("lanes", 5, flags)) {
        return;
    }
    ImGui::TableSetupColumn("integrator");
    ImGui::TableSetupColumn("order");
    ImGui::TableSetupColumn("steps");
    ImGui::TableSetupColumn("evals");
    ImGui::TableSetupColumn("worst dE/E");
    ImGui::TableHeadersRow();
    const auto cell = [](const std::string& text) {
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(text.c_str());
    };
    for (const ecs::Entity entity : ecs::children(registry, lab_entity)) { // in scene order
        const OrbitLane* found = registry.try_get<OrbitLane>(entity);
        if (found == nullptr) {
            continue;
        }
        const OrbitLane& lane = *found;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::PushID(static_cast<int>(entt::to_integral(entity)));
        ImGui::ColorButton("##color", ImVec4(lane.color.r, lane.color.g, lane.color.b, 1.0F),
                           ImGuiColorEditFlags_NoTooltip,
                           ImVec2(ImGui::GetTextLineHeight(), ImGui::GetTextLineHeight()));
        ImGui::PopID();
        ImGui::SameLine();
        const OrbitRun* run = registry.try_get<OrbitRun>(entity);
        if (run == nullptr) {
            ImGui::TextDisabled("%s", lane.integrator.name.c_str());
            continue;
        }
        if (!run->error.empty()) {
            ImGui::TextColored(ImVec4(1.0F, 0.4F, 0.4F, 1.0F), "%s", lane.integrator.name.c_str());
            ImGui::SetItemTooltip("%s", run->error.c_str());
            continue;
        }
        const sim::IntegratorMethod method = run->integrator.method();
        const sim::StepStats& totals = run->integrator.totals();
        ImGui::TextUnformatted(std::string(sim::to_string(method)).c_str());
        cell(std::format("{}", sim::traits(method).order));
        cell(std::format("{}", totals.steps));
        cell(std::format("{}", totals.evaluations));
        cell(std::format("{:.0e}", run->worst_energy_error));
        ImGui::SetItemTooltip("energy error now %.2e, worst %.2e", run->energy_error,
                              run->worst_energy_error);
    }
    ImGui::EndTable();
}

void gravity_ui(ecs::World& world) {
    const auto* runs = world.resources().find<sim::GravityRuns>();
    if (runs == nullptr || runs->runs.empty() || !ImGui::CollapsingHeader("Gravity")) {
        return;
    }
    const ecs::Registry& registry = world.registry();
    ImGui::TextDisabled("SIMD kernel: %s", sim::gravity_simd() ? "SSE2" : "none");
    for (const auto& [entity, run] : runs->runs) {
        const auto* name = registry.try_get<ecs::Name>(entity);
        ImGui::SeparatorText(name != nullptr ? name->value.c_str() : "system");
        if (!run.error.empty()) {
            ImGui::TextColored(ImVec4(1.0F, 0.4F, 0.4F, 1.0F), "%s", run.error.c_str());
            continue;
        }
        // Every evaluation pulls each affected body from every source.
        const u64 pairs = run.last.evaluations * run.affected.size() * run.sources.size();
        ImGui::TextUnformatted(std::format("{}: {} bodies moved, {} pulling", run.def.method,
                                           run.affected.size(), run.sources.size())
                                   .c_str());
        ImGui::TextUnformatted(std::format("last tick: {} steps, {} evaluations, {:.2f} M pairs",
                                           run.last.steps, run.last.evaluations,
                                           static_cast<f64>(pairs) / 1e6)
                                   .c_str());
    }
}

} // namespace sandbox
