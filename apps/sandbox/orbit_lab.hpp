// The orbit lab: a test bench for the integrators (ADR 0020).
//
// An entity with sandbox.OrbitLab is a point mass, and a reference frame
// (plato.ReferenceFrame): its children with a sandbox.OrbitLane each fly the lab's orbit
// with their own integrator (a plato.IntegratorDef asset), all at the same coarse step,
// steps_per_orbit to an orbit. Each lane's orbit is tilted about the line through
// periapsis, so they fan out and can be told apart, and each is drawn as a trail of its
// steps over the exact ellipse: where a trail leaves its ellipse is that method's error.
// Semi-implicit Euler and leapfrog turn their ellipse (the orbit precesses) but keep its
// size; RK4 shrinks it, a little each orbit; Yoshida4 and Dormand–Prince stay on it.
//
// "Orbit lab" (Sim) steps the lanes and moves them; "Orbit lab drawing" (Extract) draws
// the trails and ellipses while debug drawing shows trails. Changing the lab (the stats
// panel, the inspector) or reloading an integrator's file starts a lane again.
#pragma once

#include <plato/assets/asset_ref.hpp>
#include <plato/core/containers/thinned_history.hpp>
#include <plato/core/result.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/render/debug_draw.hpp>
#include <plato/sim/integrators.hpp>
#include <plato/sim/time_warp.hpp>

#include <string>

namespace plato::reflect {
class TypeRegistry;
}

namespace sandbox {

using namespace plato;

/// sandbox.OrbitLab (saved): the orbit every lane flies, around the entity's origin.
/// Periapsis is on the lab's +x axis; at tilt 0 the orbit is in its x-z plane, turning
/// about +y.
struct OrbitLab {
    f64 period = 20.0;          ///< s
    f64 semi_major_axis = 40.0; ///< m
    f64 eccentricity = 0.6;
    u32 steps_per_orbit = 48; ///< every lane's step: period / steps_per_orbit

    /// The point mass's gm for that period: 4 pi^2 a^3 / T^2, m^3/s^2.
    [[nodiscard]] f64 gm() const noexcept;
    /// Period and semi-major axis above 0; eccentricity in [0, 0.99]; 4-100 000 steps.
    [[nodiscard]] Result<> validate() const;
    bool operator==(const OrbitLab&) const = default;
};

/// sandbox.OrbitLane (saved): one integrator in the lab: "integrator":
/// "sandbox.integrators.rk4". A child of the lab.
struct OrbitLane {
    assets::AssetRef<sim::IntegratorDef> integrator;
    f64 tilt = 0.0; ///< rad, about the lab's x axis
    vec3 color{1.0F};

    /// Tilt finite.
    [[nodiscard]] Result<> validate() const;
};

/// A lane's energy error after one of its steps.
struct OrbitError {
    f64 time = 0.0;         ///< s of lab time
    f64 energy_error = 0.0; ///< |E / E0 - 1|
};

/// A lane's run so far (derived, never saved): "Orbit lab" adds it.
struct OrbitRun {
    sim::Integrator integrator = {};
    sim::ParticleState state = {}; ///< one body, in the lab's frame
    OrbitLab lab = {};             ///< what it started with: other values start it again
    f64 tilt = 0.0;                ///< likewise
    f64 pending = 0.0;             ///< s of lab time not yet stepped
    f64 start_energy = 0.0;        ///< J/kg
    f64 energy_error = 0.0;        ///< |E / E0 - 1| now
    f64 worst_energy_error = 0.0;
    ThinnedHistory<OrbitError> errors = ThinnedHistory<OrbitError>(2048); ///< for the graph
    render::Trail trail{};  ///< the body after each step, in the lab's frame
    std::string error = {}; ///< why it does not run (its integrator), if it does not
};

/// Registers sandbox.OrbitLab and sandbox.OrbitLane.
Result<> register_orbit_lab_types(reflect::TypeRegistry& types);
Result<> add_orbit_lab_components(ecs::ComponentTypes& components);
/// "Orbit lab" (Sim) and, when rendering, "Orbit lab drawing" (Extract).
void add_orbit_lab_systems(ecs::Schedule& schedule, bool rendering);
/// The stats panel's "Orbit lab" section: the lab's settings, a restart, and a table of
/// the lanes (steps, evaluations, energy error). Nothing without a lab.
void orbit_lab_ui(ecs::World& world);

/// The longest tick in which every lane's steps can be taken without a hitch.
[[nodiscard]] sim::WarpLimit lab_warp_limit(const ecs::World& world);

} // namespace sandbox
