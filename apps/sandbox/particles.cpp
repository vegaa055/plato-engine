#include "particles.hpp"

#include <plato/core/log.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/sim/particles.hpp>

#include <algorithm>
#include <format>
#include <string>
#include <utility>

#include "scene.hpp"
#include <imgui.h>

namespace sandbox {

namespace {

/// Where a run's particles are shown: their origin and axes, in the camera's frame.
ecs::Transform place_of(const ecs::Registry& registry, const RenderFrame& render_frame,
                        ecs::Entity entity, const sim::ParticleRun& run, f64 alpha) {
    ecs::Transform at;
    ecs::Entity frame = ecs::frame_of(registry, entity);
    if (!run.in_system) {
        // In the entity's coordinates, as its children are.
        if (registry.all_of<ecs::FrameOrigin>(entity)) {
            frame = entity;
        } else {
            at = ecs::interpolated_world_transform(registry, entity, alpha);
        }
    } else {
        // At the body, in its system's axes: a planet's spin does not turn its rings.
        at.position = ecs::interpolated_world_transform(registry, entity, alpha).position;
        const ecs::Entity system = ecs::parent_of(registry, entity);
        if (!registry.all_of<ecs::FrameOrigin>(system)) {
            at.rotation = ecs::interpolated_world_transform(registry, system, alpha).rotation;
        }
    }
    at.scale = dvec3(1.0); // particles are where they are in metres
    return frame == render_frame.frame
               ? at
               : render_frame.frames.transform(at, frame, render_frame.frame);
}

/// Steps that may wait for a frame: with more, "Particle catch-up" gives them to the GPU.
constexpr usize most_waiting = 16;

/// Starts the run's cloud if it has none, and gives it the steps up to `alpha` of the way
/// through the latest tick. False: the GPU refused, and it all stops.
bool feed(ParticleClouds& gpu, sim::ParticleRun& run, f64 alpha) {
    const auto stop = [&](const Error& error) {
        PLATO_LOG_ERROR("Particles stopped: {}", error);
        gpu.failed = true;
        gpu.views.clear();
        return false;
    };
    if (run.start) {
        const auto added = gpu.solver->add(
            *run.start, {.step = run.def.step, .softening = run.def.softening}, run.first);
        if (!added) {
            return stop(added.error());
        }
        gpu.clouds.emplace(run.id, *added);
        run.start.reset();
    }
    if (const auto advanced = gpu.solver->advance(gpu.clouds.at(run.id), run.take(alpha));
        !advanced) {
        return stop(advanced.error());
    }
    return true;
}

/// While nothing is drawn (the window is minimized) no frame takes the steps; they must
/// not pile up until one does. Any later picture is past the latest tick's start.
void particle_catch_up(ecs::World& world, const ecs::SystemContext& /*context*/) {
    auto& gpu = world.resources().get<ParticleClouds>();
    auto& runs = world.resources().get<sim::ParticleRuns>().runs;
    if (!gpu.solver || gpu.failed) {
        for (auto& [entity, run] : runs) {
            run.pending.clear(); // nobody will take them
        }
        return;
    }
    for (auto& [entity, run] : runs) {
        if (run.error.empty() && run.pending.size() > most_waiting && !feed(gpu, run, 0.0)) {
            return;
        }
    }
}

void particle_compute(ecs::World& world, const ecs::SystemContext& context) {
    auto& gpu = world.resources().get<ParticleClouds>();
    gpu.views.clear();
    if (!gpu.solver || gpu.failed) {
        return;
    }
    // Starts what is new even while the simulation is paused.
    sim::start_particles(world, context.time);
    auto& runs = world.resources().get<sim::ParticleRuns>().runs;
    std::erase_if(gpu.clouds, [&](const auto& entry) {
        for (const auto& [entity, run] : runs) {
            if (run.id == entry.first) {
                return false;
            }
        }
        gpu.solver->remove(entry.second);
        return true;
    });
    const RenderFrame& render_frame = world.resources().get<RenderFrame>();
    for (auto& [entity, run] : runs) {
        if (!run.error.empty()) {
            continue;
        }
        // Behind the clock: "Particles" is switched off, and they hold still.
        const bool behind = run.time < context.time - 1e-9 * std::max(1.0, context.time);
        const f64 alpha = behind ? 1.0 : context.alpha;
        if (!feed(gpu, run, alpha)) {
            return;
        }
        const ecs::Transform at =
            place_of(world.registry(), render_frame, entity, run, context.alpha);
        render::ParticleView view = gpu.solver->view(gpu.clouds.at(run.id));
        view.position = at.position;
        view.orientation = at.rotation;
        view.ahead = static_cast<f32>(run.steps_ahead(alpha));
        view.size = run.def.size;
        view.brightness = run.def.brightness;
        view.sunlit = run.def.sunlit;
        gpu.views.push_back(view);
    }
}

} // namespace

void init_particles(ecs::World& world, const rhi::Device* device) {
    auto& gpu = world.resources().emplace<ParticleClouds>();
    world.resources().emplace<sim::ParticleRuns>();
    if (device == nullptr) {
        return;
    }
    if (auto solver = particles::ParticleSolver::create(*device)) {
        gpu.solver.emplace(std::move(*solver));
    } else {
        PLATO_LOG_WARN("No particle solver ({}); particle systems will not run", solver.error());
    }
}

void add_particle_systems(ecs::Schedule& schedule) {
    sim::add_particle_systems(schedule);
    schedule.add(ecs::Phase::PostSim, "Particle catch-up", particle_catch_up);
    schedule.add(ecs::Phase::Extract, "Particle compute", particle_compute);
}

void particles_ui(const ecs::World& world) {
    const auto* gpu = world.resources().find<ParticleClouds>();
    const auto* runs = world.resources().find<sim::ParticleRuns>();
    if (gpu == nullptr || runs == nullptr || runs->runs.empty() ||
        !ImGui::CollapsingHeader("Particles")) {
        return;
    }
    const auto text = [](const std::string& line) { ImGui::TextUnformatted(line.c_str()); };
    if (!gpu->solver || gpu->failed) {
        text("not running: see the log");
        return;
    }
    const particles::SolverStats stats = gpu->solver->stats();
    text(std::format("{:.2f} ms of GPU a step; {} steps in {} submissions", stats.step_ms,
                     stats.steps, stats.submissions));
    if (stats.waited_ms > 0.5) {
        text(std::format("waited {:.1f} ms for the GPU", stats.waited_ms));
    }
    for (const auto& [entity, run] : runs->runs) {
        const auto* name = world.registry().try_get<ecs::Name>(entity);
        ImGui::SeparatorText(name != nullptr ? name->value.c_str() : "particles");
        if (!run.error.empty()) {
            text(run.error);
            continue;
        }
        text(std::format("{} particles, {} of them pulling; {} bodies", run.count, run.pulling,
                         run.bodies.size()));
        text(std::format("steps of {:.4g} s, {:.3g} G pairs each; {} taken", run.def.step,
                         run.pairs_per_step() / 1e9, run.steps));
    }
}

} // namespace sandbox
