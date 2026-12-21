// A craft's sums, without Jolt (ADR 0028): its thrusters' layout and how to throttle
// them, its controllers and its wheels.
#pragma once

#include <plato/physics/craft.hpp>

#include <vector>

namespace plato::physics::detail {

/// A thruster as the craft uses it: about its centre of mass, at full throttle.
struct Thruster {
    dvec3 position{0.0};  ///< m, from the centre of mass, in the craft's axes
    dvec3 direction{0.0}; ///< unit
    f64 thrust = 0.0;     ///< N
    f64 flow = 0.0;       ///< kg/s
};

/// What the thrusters give at a set of throttles.
struct Allocation {
    std::vector<f64> throttles;
    dvec3 force{0.0};  ///< N, in the craft's axes
    dvec3 torque{0.0}; ///< N m, about the centre of mass
    f64 flow = 0.0;    ///< kg/s of fuel

    /// Everything times `fraction` (when the fuel runs out part way through a step).
    void scale(f64 fraction);
};

/// A craft's thrusters, for its centre of mass and scale.
class CraftModel {
public:
    CraftModel() = default;
    /// `kinds[i]` is the definition of `def.thrusters[i]`.
    CraftModel(const CraftDef& def, const std::vector<const ThrusterDef*>& kinds,
               const dvec3& scale, const dvec3& center_of_mass);

    /// The throttles that give `force` and `torque` (in the craft's axes), each 0 to 1.
    /// If no throttles can, torque comes first: the force is cut back along its
    /// direction until it fits with all of the torque (and if the torque alone does not
    /// fit, it is cut back too, with no force). Thrusters that would only push against
    /// others stay off.
    [[nodiscard]] Allocation allocate(const dvec3& force, const dvec3& torque) const;

    /// The most force (or torque) the thrusters give along each axis, positive or
    /// negative as `sign`'s components are.
    [[nodiscard]] dvec3 most_force(const dvec3& sign) const;
    [[nodiscard]] dvec3 most_torque(const dvec3& sign) const;

    /// Total thrust over total flow at full throttle; 0 without thrusters.
    [[nodiscard]] f64 exhaust_velocity() const;
    [[nodiscard]] const std::vector<Thruster>& thrusters() const { return thrusters_; }

private:
    /// Least squares, throttles boxed to [0, 1]; `residual` is what is left unmet.
    [[nodiscard]] Allocation solve(const dvec3& force, const dvec3& torque, f64& residual) const;
    /// Whether a solve met what was asked, to rounding.
    [[nodiscard]] bool fits(f64 residual, const dvec3& force, const dvec3& torque) const;

    std::vector<Thruster> thrusters_;
    f64 length_ = 1.0; ///< m: torque / length is weighed as a force
    dvec3 force_plus_{0.0}, force_minus_{0.0};
    dvec3 torque_plus_{0.0}, torque_minus_{0.0};
};

/// A PID controller's memory.
struct PidState {
    dvec3 integral{0.0};
    dvec3 previous{0.0}; ///< the latest measurement
    bool primed = false;
};

/// The acceleration that moves `measured` towards `target`, per axis, over a step of `h`.
[[nodiscard]] dvec3 control(const Pid& gains, PidState& state, const dvec3& target,
                            const dvec3& measured, f64 h);

/// The torque the wheels give for `wanted`, over a step of `h`, without any axis
/// going past its most torque or holding more than its most momentum. `momentum` is
/// what they hold now; giving the craft torque t takes t h from it.
[[nodiscard]] dvec3 wheel_torque(const ReactionWheels& wheels, const dvec3& momentum,
                                 const dvec3& wanted, f64 h);

} // namespace plato::physics::detail
