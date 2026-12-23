// Orbits on screen: what the bodies on rails do and where the coasting craft will go
// (plato::sim, rails.hpp; ADR 0023).
//
// "Orbit drawing" (Extract) draws, while debug drawing shows orbits: each plato.Orbit's
// ellipse, the sphere of influence and the five Lagrange points of each body on one, and
// each plato.Coast's path as far as it is worked out. A path is drawn as the camera's body
// sees it (the one whose frame the camera is in, else the root): past a moon, it is the
// curve really flown, not a conic about where the moon is now.
#pragma once

#include <plato/ecs/schedule.hpp>
#include <plato/ecs/world.hpp>

namespace sandbox {

using namespace plato;

/// "Orbit drawing", and "Orbit lines" (sandbox.OrbitLine), which debug drawing does not
/// switch. After "Debug shapes", into the same DebugDraw.
void add_orbit_drawing(ecs::Schedule& schedule);
/// The stats panel's "Orbits" section, at simulated time `time`: each craft's orbit, what
/// its path meets next and buttons to burn; each body's orbit. Nothing without either.
void orbits_ui(ecs::World& world, f64 time);

} // namespace sandbox
