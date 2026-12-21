// The sandbox's view of the simulation's diagnostics (ADR 0022).
//
// The Diagnostics window (F4) graphs, live, what every probed gravity system
// (plato.GravityProbe) keeps: the drift of its energy, momentum and angular momentum, and
// its energies; and the orbit lab's energy errors, its integrators side by side. A
// probe's samples are exported as CSV from there, or at exit with --probe-csv FILE.
#pragma once

#include <plato/core/result.hpp>
#include <plato/ecs/world.hpp>

#include <filesystem>

namespace sandbox {

using namespace plato;

/// The Diagnostics window; its export buttons write into `csv_directory`.
void diagnostics_window(ecs::World& world, const std::filesystem::path& csv_directory, bool* open);

/// The stats panel's "Gravity" section: each N-body system (plato.GravitySystem) with
/// its integrator, bodies, sources, the latest tick's steps and pair interactions, and
/// its drift if it is probed. Nothing without one.
void gravity_ui(ecs::World& world);

/// The stats panel's "Rigid bodies" section: spaces, bodies, how many are awake, the
/// latest tick's steps, and each space's momentum and energy. Nothing without bodies.
void rigid_body_ui(ecs::World& world);

/// Writes every probed system's samples to one CSV file, systems by name. An error if
/// there are none.
[[nodiscard]] Result<> write_probe_csv(const ecs::World& world, const std::filesystem::path& path);

} // namespace sandbox
