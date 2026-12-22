// Particle systems in the sandbox (ADR 0034): plato.ParticleSystem entities, moved on the
// GPU by a particles::ParticleSolver and drawn from its buffers.
//
// "Particles" (PostSim, plato::sim) says which steps are due; "Particle compute" (Extract)
// gives the GPU those the picture has reached, and says where each cloud is to be shown.
// "Particle catch-up" (PostSim) gives them instead while no picture is drawn.
#pragma once

#include <plato/ecs/schedule.hpp>
#include <plato/ecs/world.hpp>
#include <plato/particles/solver.hpp>
#include <plato/render/particles.hpp>

#include <optional>
#include <unordered_map>
#include <vector>

namespace sandbox {

using namespace plato;

/// The GPU's side of the world's particle systems (a resource).
struct ParticleClouds {
    std::optional<particles::ParticleSolver> solver;    ///< none: no GPU, or no shaders
    std::unordered_map<u64, particles::CloudId> clouds; ///< by sim::ParticleRun::id
    std::vector<render::ParticleView> views;            ///< to draw this frame
    bool failed = false; ///< the GPU refused something; logged, and it stops
};

/// Adds the resource, with a solver on `device` (null: none).
void init_particles(ecs::World& world, const rhi::Device* device);
/// The three systems. Only for a program that draws.
void add_particle_systems(ecs::Schedule& schedule);
/// The stats panel's "Particles" section. Nothing without a system.
void particles_ui(const ecs::World& world);

} // namespace sandbox
