// Craft definitions' checks, and a craft's sums: thruster allocation, controllers and
// wheels (ADR 0028). Jolt is applied in physics_world.cpp.
#include <plato/physics/craft.hpp>

#include <algorithm>
#include <cmath>

#include "craft_model.hpp"

namespace plato::physics {

namespace {

bool finite(const dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool positive(f64 value) {
    return value > 0.0 && std::isfinite(value);
}

bool not_negative(f64 value) {
    return value >= 0.0 && std::isfinite(value);
}

bool not_negative(const dvec3& v) {
    return not_negative(v.x) && not_negative(v.y) && not_negative(v.z);
}

} // namespace

Result<> ThrusterDef::validate() const {
    if (!positive(thrust) || !positive(isp)) {
        return fail(ErrorCode::InvalidData, "thrust and isp must be above 0, not {} N and {} s",
                    thrust, isp);
    }
    return {};
}

Result<> ThrusterMount::validate() const {
    if (def.name.empty()) {
        return fail(ErrorCode::InvalidData, "a thruster needs a def (a plato.ThrusterDef)");
    }
    if (!finite(position)) {
        return fail(ErrorCode::InvalidData, "position must be finite");
    }
    if (!finite(direction) || glm::length(direction) < 1e-9) {
        return fail(ErrorCode::InvalidData, "direction must be finite, and not (0, 0, 0)");
    }
    return {};
}

Result<> ReactionWheels::validate() const {
    if (!not_negative(torque) || !not_negative(momentum)) {
        return fail(ErrorCode::InvalidData, "wheels' torque and momentum must be 0 or more");
    }
    return {};
}

Result<> Pid::validate() const {
    if (!not_negative(kp) || !not_negative(ki) || !not_negative(kd) ||
        !not_negative(integral_limit)) {
        return fail(ErrorCode::InvalidData,
                    "kp, ki, kd and integral_limit must be 0 or more, not {}, {}, {} and {}", kp,
                    ki, kd, integral_limit);
    }
    return {};
}

Result<> FlightAssistDef::validate() const {
    if (!not_negative(max_rate) || !not_negative(max_speed)) {
        return fail(ErrorCode::InvalidData, "max_rate and max_speed must be 0 or more");
    }
    if (auto valid = rotation.validate(); !valid) {
        return fail(valid.error().code, "rotation: {}", valid.error().message);
    }
    if (auto valid = translation.validate(); !valid) {
        return fail(valid.error().code, "translation: {}", valid.error().message);
    }
    return {};
}

Result<> CraftDef::validate() const {
    if (!positive(dry_mass)) {
        return fail(ErrorCode::InvalidData, "dry_mass must be above 0 kg, not {}", dry_mass);
    }
    if (!not_negative(fuel)) {
        return fail(ErrorCode::InvalidData, "fuel must be 0 kg or more, not {}", fuel);
    }
    for (usize i = 0; i < thrusters.size(); ++i) {
        if (auto valid = thrusters[i].validate(); !valid) {
            return fail(valid.error().code, "thrusters[{}]: {}", i, valid.error().message);
        }
    }
    if (auto valid = wheels.validate(); !valid) {
        return fail(valid.error().code, "wheels: {}", valid.error().message);
    }
    return {};
}

namespace detail {

void Allocation::scale(f64 fraction) {
    for (f64& throttle : throttles) {
        throttle *= fraction;
    }
    force *= fraction;
    torque *= fraction;
    flow *= fraction;
}

CraftModel::CraftModel(const CraftDef& def, const std::vector<const ThrusterDef*>& kinds,
                       const dvec3& scale, const dvec3& center_of_mass) {
    f64 spread = 0.0;
    for (usize i = 0; i < def.thrusters.size(); ++i) {
        const ThrusterMount& mount = def.thrusters[i];
        const ThrusterDef& kind = *kinds[i];
        Thruster thruster{.position = mount.position * scale - center_of_mass,
                          .direction = glm::normalize(mount.direction),
                          .thrust = kind.thrust,
                          .flow = kind.thrust / (kind.isp * standard_gravity)};
        spread += glm::dot(thruster.position, thruster.position);
        const dvec3 force = thruster.thrust * thruster.direction;
        const dvec3 torque = glm::cross(thruster.position, force);
        force_plus_ += glm::max(force, dvec3(0.0));
        force_minus_ += glm::max(-force, dvec3(0.0));
        torque_plus_ += glm::max(torque, dvec3(0.0));
        torque_minus_ += glm::max(-torque, dvec3(0.0));
        thrusters_.push_back(thruster);
    }
    if (!thrusters_.empty()) {
        length_ = std::max(1.0, std::sqrt(spread / static_cast<f64>(thrusters_.size())));
    }
}

Allocation CraftModel::allocate(const dvec3& force, const dvec3& torque) const {
    // Torque comes first: a craft that tumbles goes nowhere it was meant to. If the
    // thrusters cannot give both, the force is cut back, along its own direction, to the
    // most they can give with all of the torque; if they cannot give even the torque,
    // it is cut back too, with no force.
    f64 residual = 0.0;
    Allocation both = solve(force, torque, residual);
    if (fits(residual, force, torque)) {
        return both;
    }
    const auto most = [&](const dvec3& f, const dvec3& t, bool cut_force) {
        Allocation best = solve(cut_force ? dvec3(0.0) : f, cut_force ? t : dvec3(0.0), residual);
        f64 low = 0.0;
        f64 high = 1.0;
        for (int halving = 0; halving < 24; ++halving) {
            const f64 mid = 0.5 * (low + high);
            const dvec3 tried_force = cut_force ? mid * f : dvec3(0.0);
            const dvec3 tried_torque = cut_force ? t : mid * t;
            Allocation tried = solve(tried_force, tried_torque, residual);
            if (fits(residual, tried_force, tried_torque)) {
                best = std::move(tried);
                low = mid;
            } else {
                high = mid;
            }
        }
        return best;
    };
    static_cast<void>(solve(dvec3(0.0), torque, residual)); // the torque alone
    if (fits(residual, dvec3(0.0), torque)) {
        return most(force, torque, true);
    }
    return most(dvec3(0.0), torque, false);
}

bool CraftModel::fits(f64 residual, const dvec3& force, const dvec3& torque) const {
    const f64 asked = glm::length(force) + glm::length(torque) / length_;
    return residual <= 1e-9 * asked + 1e-12;
}

Allocation CraftModel::solve(const dvec3& force, const dvec3& torque, f64& residual) const {
    // Least squares in throttles boxed to [0, 1], by coordinate descent from all off:
    // each throttle in turn takes the value that best closes what is left, given the
    // others. A thruster whose push would only add to what is left never comes on, so
    // opposite thrusters are not fired against each other. Convex: it converges.
    const usize count = thrusters_.size();
    Allocation result;
    result.throttles.assign(count, 0.0);
    residual = std::sqrt(glm::dot(force, force) + glm::dot(torque, torque) / (length_ * length_));
    if (count == 0) {
        return result;
    }
    struct Column {
        dvec3 force;
        dvec3 torque; ///< divided by length_, so it is weighed as a force
        f64 norm2;
    };
    std::vector<Column> columns(count);
    for (usize i = 0; i < count; ++i) {
        const Thruster& t = thrusters_[i];
        const dvec3 f = t.thrust * t.direction;
        const dvec3 m = glm::cross(t.position, f) / length_;
        columns[i] = {.force = f, .torque = m, .norm2 = glm::dot(f, f) + glm::dot(m, m)};
    }
    dvec3 left_force = force;
    dvec3 left_torque = torque / length_;
    std::vector<f64>& u = result.throttles;
    for (int sweep = 0; sweep < 200; ++sweep) {
        f64 moved = 0.0;
        for (usize i = 0; i < count; ++i) {
            const Column& c = columns[i];
            const f64 step =
                (glm::dot(c.force, left_force) + glm::dot(c.torque, left_torque)) / c.norm2;
            const f64 next = std::clamp(u[i] + step, 0.0, 1.0);
            const f64 change = next - u[i];
            if (change != 0.0) {
                left_force -= change * c.force;
                left_torque -= change * c.torque;
                u[i] = next;
                moved = std::max(moved, std::abs(change));
            }
        }
        if (moved < 1e-12) {
            break;
        }
    }
    residual = std::sqrt(glm::dot(left_force, left_force) + glm::dot(left_torque, left_torque));
    for (usize i = 0; i < count; ++i) {
        const Thruster& t = thrusters_[i];
        const dvec3 f = u[i] * t.thrust * t.direction;
        result.force += f;
        result.torque += glm::cross(t.position, f);
        result.flow += u[i] * t.flow;
    }
    return result;
}

dvec3 CraftModel::most_force(const dvec3& sign) const {
    return {sign.x < 0.0 ? force_minus_.x : force_plus_.x,
            sign.y < 0.0 ? force_minus_.y : force_plus_.y,
            sign.z < 0.0 ? force_minus_.z : force_plus_.z};
}

dvec3 CraftModel::most_torque(const dvec3& sign) const {
    return {sign.x < 0.0 ? torque_minus_.x : torque_plus_.x,
            sign.y < 0.0 ? torque_minus_.y : torque_plus_.y,
            sign.z < 0.0 ? torque_minus_.z : torque_plus_.z};
}

f64 CraftModel::exhaust_velocity() const {
    f64 thrust = 0.0;
    f64 flow = 0.0;
    for (const Thruster& t : thrusters_) {
        thrust += t.thrust;
        flow += t.flow;
    }
    return flow > 0.0 ? thrust / flow : 0.0;
}

dvec3 control(const Pid& gains, PidState& state, const dvec3& target, const dvec3& measured,
              f64 h) {
    const dvec3 error = target - measured;
    dvec3 out = gains.kp * error;
    if (gains.ki > 0.0) {
        state.integral += error * h;
        const f64 most = gains.integral_limit / gains.ki;
        state.integral = glm::clamp(state.integral, dvec3(-most), dvec3(most));
        out += gains.ki * state.integral;
    }
    if (gains.kd > 0.0 && state.primed && h > 0.0) {
        out -= gains.kd * (measured - state.previous) / h; // on the measurement: no kick
    }
    state.previous = measured;
    state.primed = true;
    return out;
}

dvec3 wheel_torque(const ReactionWheels& wheels, const dvec3& momentum, const dvec3& wanted,
                   f64 h) {
    dvec3 torque(0.0);
    for (int axis = 0; axis < 3; ++axis) {
        f64 low = -wheels.torque[axis];
        f64 high = wheels.torque[axis];
        if (h > 0.0) {
            // Afterwards they hold momentum - t h, within +-most.
            low = std::max(low, (momentum[axis] - wheels.momentum) / h);
            high = std::min(high, (momentum[axis] + wheels.momentum) / h);
        }
        // Past their most (set from outside), they give nothing rather than all at once.
        torque[axis] = low <= high ? std::clamp(wanted[axis], low, high) : 0.0;
    }
    return torque;
}

} // namespace detail

} // namespace plato::physics
