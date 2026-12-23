#include "diagnostics.hpp"

#include <plato/core/file.hpp>
#include <plato/core/log.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/physics/bodies.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#include "damage.hpp"
#include "orbit_lab.hpp"
#include <imgui.h>
#include <implot.h>

namespace sandbox {

namespace {

struct NamedRun {
    std::string name;
    ecs::Entity entity = ecs::null_entity;
};

/// The gravity systems that have run, by name.
std::vector<NamedRun> systems_by_name(const ecs::World& world) {
    std::vector<NamedRun> systems;
    const auto* runs = world.resources().find<sim::GravityRuns>();
    if (runs == nullptr) {
        return systems;
    }
    for (const auto& [entity, run] : runs->runs) {
        const auto* name = world.registry().try_get<ecs::Name>(entity);
        systems.push_back({.name = name != nullptr ? name->value : "system", .entity = entity});
    }
    std::ranges::sort(systems, [](const NamedRun& a, const NamedRun& b) {
        return a.name != b.name ? a.name < b.name
                                : entt::to_integral(a.entity) < entt::to_integral(b.entity);
    });
    return systems;
}

Result<> write_csv(const std::filesystem::path& path, const std::string& text) {
    if (path.has_parent_path()) {
        std::error_code ignored; // write_text reports it
        std::filesystem::create_directories(path.parent_path(), ignored);
    }
    return files::write_text(path, text);
}

/// A system's name as a file's: letters, digits and dashes.
std::string file_name(std::string_view name) {
    std::string out;
    for (const char c : name) {
        const bool plain =
            (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        out += plain ? c : '-';
    }
    return out;
}

/// Plots one number of each sample against its time, up to the latest one (which the
/// thinned history may not hold yet).
void plot_samples(const char* label, const sim::ProbeRun& run,
                  f64 (*value)(const sim::ProbeSample&), const ImVec4& color) {
    struct Series {
        const sim::ProbeRun* run;
        f64 (*value)(const sim::ProbeSample&);
    };
    Series series{.run = &run, .value = value};
    const auto point = [](int index, void* data) {
        const auto& s = *static_cast<const Series*>(data);
        const auto kept = s.run->history.values();
        const auto i = static_cast<usize>(index);
        const sim::ProbeSample& sample = i < kept.size() ? kept[i] : s.run->latest;
        return ImPlotPoint(sample.totals.time, s.value(sample));
    };
    ImPlotSpec spec;
    spec.LineColor = color;
    spec.LineWeight = 1.5F * ImGui::GetStyle().FontScaleDpi;
    ImPlot::PlotLineG(label, point, &series, static_cast<int>(run.history.size()) + 1, spec);
}

/// Starts a graph over simulated time that follows its data.
bool begin_graph(const char* title, const char* unit, f32 height) {
    const ImVec2 size(-1.0F, height * ImGui::GetStyle().FontScaleDpi);
    if (!ImPlot::BeginPlot(title, size, ImPlotFlags_NoMenus)) {
        return false;
    }
    ImPlot::SetupAxes(nullptr, unit, ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
    ImPlot::SetupAxisFormat(ImAxis_X1, "%g s");
    ImPlot::SetupAxisFormat(ImAxis_Y1, "%.1e");
    ImPlot::SetupLegend(ImPlotLocation_NorthWest);
    return true;
}

// Linear colours, as the overlay draws them (debug_ui.hpp).
const ImVec4 red(1.0F, 0.12F, 0.05F, 1.0F);
const ImVec4 green(0.08F, 0.6F, 0.12F, 1.0F);
const ImVec4 blue(0.08F, 0.3F, 1.0F, 1.0F);
const ImVec4 pale(0.6F, 0.6F, 0.6F, 1.0F);
const ImVec4 error_color(1.0F, 0.4F, 0.4F, 1.0F);

void text(const std::string& line) {
    ImGui::TextUnformatted(line.c_str());
}

void probe_graphs(const NamedRun& system, sim::GravityRun& run,
                  const std::filesystem::path& csv_directory) {
    const sim::ProbeRun& probe = *run.probe;
    const sim::SystemTotals& now = probe.latest.totals;
    text(std::format("{}, {} bodies; {} samples, {} kept", run.def.method, run.affected.size(),
                     probe.measured, probe.history.size()));
    ImGui::SameLine();
    const bool restart = ImGui::SmallButton("restart");
    ImGui::SetItemTooltip("Measure drift from here on");
    ImGui::SameLine();
    if (ImGui::SmallButton("export CSV")) {
        const std::filesystem::path path = csv_directory / (file_name(system.name) + ".csv");
        if (auto written =
                write_csv(path, sim::probe_csv_header() + sim::probe_csv_rows(system.name, probe));
            !written) {
            PLATO_LOG_ERROR("Probe not exported: {}", written.error());
        } else {
            PLATO_LOG_INFO("Exported {} samples of {} to {}", probe.history.size(), system.name,
                           path.string());
        }
    }
    ImGui::SetItemTooltip("Write the samples to %s", csv_directory.string().c_str());

    if (begin_graph("Energy drift", "dE/|E0|", 135.0F)) {
        plot_samples("energy", probe, [](const auto& s) { return s.drift.energy; }, red);
        ImPlot::EndPlot();
    }
    if ((now.momentum_kept || now.angular_momentum_kept) &&
        begin_graph("Momentum drift", "relative", 125.0F)) {
        if (now.momentum_kept) {
            plot_samples("momentum", probe, [](const auto& s) { return s.drift.momentum; }, green);
        }
        if (now.angular_momentum_kept) {
            plot_samples(
                "angular momentum", probe, [](const auto& s) { return s.drift.angular_momentum; },
                blue);
        }
        ImPlot::EndPlot();
    }
    if (!now.momentum_kept) {
        ImGui::TextDisabled("A body is held in place, so momentum is not kept");
    }
    if (begin_graph("Energy", now.per_unit_mass ? "J (1 kg each)" : "J", 125.0F)) {
        plot_samples("kinetic", probe, [](const auto& s) { return s.totals.kinetic; }, red);
        plot_samples("potential", probe, [](const auto& s) { return s.totals.potential; }, blue);
        plot_samples("total", probe, [](const auto& s) { return s.totals.energy(); }, pale);
        ImPlot::EndPlot();
    }
    if (restart) {
        run.probe.reset(); // "Gravity" starts another on its next tick
    }
}

void orbit_lab_graph(const ecs::Registry& registry) {
    const auto labs = registry.view<OrbitLab>();
    if (labs.empty() ||
        !ImGui::CollapsingHeader("Orbit lab integrators", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    const ImVec2 size(-1.0F, 185.0F * ImGui::GetStyle().FontScaleDpi);
    // Padding is linear: on a log axis it would reach below 0, and show 1e-300 and up.
    ImPlot::PushStyleVar(ImPlotStyleVar_FitPadding, ImVec2(0.0F, 0.0F));
    if (!ImPlot::BeginPlot("Energy error", size, ImPlotFlags_NoMenus)) {
        ImPlot::PopStyleVar();
        return;
    }
    ImPlot::SetupAxes(nullptr, "|dE/E0|", ImPlotAxisFlags_AutoFit, ImPlotAxisFlags_AutoFit);
    ImPlot::SetupAxisFormat(ImAxis_X1, "%g s");
    ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
    ImPlot::SetupLegend(ImPlotLocation_SouthEast);
    for (const ecs::Entity entity : ecs::children(registry, labs.front())) { // in scene order
        const auto* lane = registry.try_get<OrbitLane>(entity);
        const auto* run = registry.try_get<OrbitRun>(entity);
        if (lane == nullptr || run == nullptr || run->errors.empty()) {
            continue;
        }
        const auto point = [](int index, void* data) {
            const auto& errors = static_cast<const OrbitRun*>(data)->errors;
            const OrbitError& sample = errors.values()[static_cast<usize>(index)];
            // A log axis has no 0: an exact sample sits at rounding's size.
            return ImPlotPoint(sample.time, std::max(sample.energy_error, 1e-16));
        };
        ImPlotSpec spec;
        spec.LineColor = ImVec4(lane->color.r, lane->color.g, lane->color.b, 1.0F);
        spec.LineWeight = 1.5F * ImGui::GetStyle().FontScaleDpi;
        OrbitRun* data = const_cast<OrbitRun*>(run); // ImPlot's getter takes void*; read only
        ImPlot::PlotLineG(std::string(sim::to_string(run->integrator.method())).c_str(), point,
                          data, static_cast<int>(run->errors.size()), spec);
    }
    ImPlot::EndPlot();
    ImPlot::PopStyleVar();
}

} // namespace

void diagnostics_window(ecs::World& world, const std::filesystem::path& csv_directory, bool* open) {
    const f32 scale = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowPos(ImVec2(400.0F * scale, 10.0F * scale), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(520.0F * scale, 690.0F * scale), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Diagnostics (F4)", open)) {
        ImGui::End();
        return;
    }
    bool any = false;
    for (const NamedRun& system : systems_by_name(world)) {
        sim::GravityRun& run = world.resources().get<sim::GravityRuns>().runs.at(system.entity);
        if (!run.probe) {
            continue;
        }
        any = true;
        ImGui::PushID(static_cast<int>(entt::to_integral(system.entity)));
        if (ImGui::CollapsingHeader(system.name.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            if (!run.error.empty()) {
                ImGui::TextColored(error_color, "%s", run.error.c_str());
            }
            probe_graphs(system, run, csv_directory);
        }
        ImGui::PopID();
    }
    if (!any) {
        ImGui::TextDisabled("No gravity system has a plato.GravityProbe");
    }
    orbit_lab_graph(world.registry());
    ImGui::End();
}

void rigid_body_ui(ecs::World& world) {
    const auto* physics = world.resources().find<physics::PhysicsWorld>();
    if (physics == nullptr) {
        return;
    }
    const physics::PhysicsStats stats = physics->stats();
    if (stats.bodies == 0 || !ImGui::CollapsingHeader("Rigid bodies")) {
        return;
    }
    text(std::format("{} bodies in {} spaces, {} awake, {} joints; {} steps last tick",
                     stats.bodies, stats.spaces, stats.awake, stats.joints, stats.steps));
    if (stats.ground_patches > 0 || stats.dug_out > 0) {
        text(std::format("ground: {} patches; {} made last tick, in {:.2f} ms{}",
                         stats.ground_patches, stats.ground_made, stats.ground_ms,
                         stats.dug_out > 0 ? std::format("; {} bodies dug out", stats.dug_out)
                                           : std::string()));
    }
    const auto space = [&](ecs::Entity frame, std::string_view name) {
        const physics::BodyTotals totals = physics->totals(frame);
        if (totals.bodies > 0) {
            text(std::format("{}: {} moving, |p| {:.4g} kg m/s, |L| {:.4g} kg m2/s, KE {:.4g} J",
                             name, totals.bodies, glm::length(totals.momentum),
                             glm::length(totals.angular_momentum), totals.kinetic_energy));
        }
    };
    if (const auto* rails = world.resources().find<physics::RailStats>();
        rails != nullptr && rails->on_rails + rails->off_rails > 0) {
        text(std::format("rail switches: {} on rails, {} simulated in full; {} promoted, {} "
                         "demoted{}",
                         rails->on_rails, rails->off_rails, rails->promotions, rails->demotions,
                         rails->held.empty() ? "" : std::format(", {} held", rails->held.size())));
    }
    space(ecs::null_entity, "world");
    for (auto [frame, reference] : world.registry().view<sim::ReferenceFrame>().each()) {
        const auto* name = world.registry().try_get<ecs::Name>(frame);
        space(frame, name != nullptr ? name->value : std::string("frame"));
    }
    for (auto [entity, craft] : world.registry().view<physics::Craft>().each()) {
        const auto status = physics->craft_of(entity);
        if (!status) {
            continue;
        }
        const auto* name = world.registry().try_get<ecs::Name>(entity);
        ImGui::SeparatorText(name != nullptr ? name->value.c_str() : "craft");
        text(std::format("{:.0f} kg, {:.1f} kg of fuel: {:.1f} m/s of delta-v left", status->mass,
                         status->fuel, status->delta_v));
        if (const auto* at = world.registry().try_get<ecs::Transform>(entity)) {
            if (const auto below =
                    physics->ground_below(ecs::parent_of(world.registry(), entity), at->position)) {
                const dvec3 v = world.registry().get<physics::RigidBody>(entity).velocity;
                const f64 climb = glm::dot(v, below->up);
                text(std::format("{:.1f} m over the ground, {:+.1f} m/s up, {:.1f} m/s across",
                                 below->altitude, climb, glm::length(v - climb * below->up)));
            }
        }
        if (status->carried > 0.0) {
            text(std::format("carrying {:.0f} kg fixed to it", status->carried));
        }
        if (const auto* port = world.registry().try_get<physics::DockingPort>(entity)) {
            text(port->joint.empty() ? std::string(port->armed ? "port free" : "port clearing")
                                     : std::string("docked (U undocks)"));
        }
        const auto firing = std::ranges::count_if(status->thrusts, [](f64 t) { return t >= 1.0; });
        text(std::format("thrust {:.0f} N, torque {:.0f} N m: {} of {} thrusters firing",
                         glm::length(status->force), glm::length(status->torque), firing,
                         status->thrusts.size()));
        text(std::format("wheels hold {:.0f} N m s", glm::length(status->wheel_momentum)));
        if (const auto* hull = world.registry().try_get<Hull>(entity)) {
            text(std::format("hull {:.0f}%{}", 100.0 * hull->integrity,
                             hull->integrity <= 0.0 ? ": broken, its controls dead" : ""));
        }
        if (const auto* controls = world.registry().try_get<physics::CraftControls>(entity)) {
            text(std::format("assist: holds rate of turn {}, holds velocity {} (T)",
                             controls->assist_rotation ? "on" : "off",
                             controls->assist_translation ? "on" : "off"));
        }
    }
}

void gravity_ui(ecs::World& world) {
    const std::vector<NamedRun> systems = systems_by_name(world);
    if (systems.empty() || !ImGui::CollapsingHeader("Gravity")) {
        return;
    }
    ImGui::TextDisabled("SIMD kernel: %s", sim::gravity_simd() ? "SSE2" : "none");
    for (const NamedRun& system : systems) {
        sim::GravityRun& run = world.resources().get<sim::GravityRuns>().runs.at(system.entity);
        ImGui::SeparatorText(system.name.c_str());
        if (!run.error.empty()) {
            ImGui::TextColored(error_color, "%s", run.error.c_str());
            continue;
        }
        // The latest evaluation's work, for each of the tick's.
        const u64 pairs = run.last.evaluations * run.pulls;
        text(std::format("{}{}: {} bodies moved, {} pulling", sim::to_string(run.active().method()),
                         run.warping ? " (warp)" : "", run.affected.size(), run.sources.size()));
        text(std::format("last tick: {} steps, {} evaluations, {:.2f} M pairs", run.last.steps,
                         run.last.evaluations, static_cast<f64>(pairs) / 1e6));
        if (run.theta > 0.0) {
            const f64 direct = static_cast<f64>(run.affected.size()) *
                               static_cast<f64>(std::max<usize>(run.sources.size(), 1));
            text(std::format("Barnes-Hut, theta {:.2f}: {} cells, {:.1f}% of the direct sum's work",
                             run.theta, run.tree.stats().nodes,
                             100.0 * static_cast<f64>(run.pulls) / std::max(direct, 1.0)));
            ImGui::PushID(system.name.c_str());
            if (ImGui::SmallButton("Compare with the direct sum")) {
                static_cast<void>(sim::tree_error(run));
            }
            ImGui::PopID();
            if (run.compared) {
                text(std::format("typical error {:.1e}, worst {:.1e} (of {} bodies)",
                                 run.compared->typical, run.compared->worst,
                                 run.compared->samples));
            }
        }
        if (run.probe) {
            text(std::format("energy drift {:+.1e}, worst {:.1e} (F4: graphs)",
                             run.probe->latest.drift.energy, run.probe->worst.energy));
        }
    }
}

Result<> write_probe_csv(const ecs::World& world, const std::filesystem::path& path) {
    std::string csv = sim::probe_csv_header();
    usize samples = 0;
    for (const NamedRun& system : systems_by_name(world)) {
        const auto& run = world.resources().get<sim::GravityRuns>().runs.at(system.entity);
        if (run.probe) {
            csv += sim::probe_csv_rows(system.name, *run.probe);
            samples += run.probe->history.size();
        }
    }
    if (samples == 0) {
        return fail(ErrorCode::NotFound, "no gravity system has been probed");
    }
    if (auto written = write_csv(path, csv); !written) {
        return written;
    }
    PLATO_LOG_INFO("Exported {} probe samples to {}", samples, path.string());
    return {};
}

} // namespace sandbox
