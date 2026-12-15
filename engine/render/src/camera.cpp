#include <plato/render/camera.hpp>

#include <algorithm>
#include <cmath>

namespace plato::render {

mat4 Camera::view_rotation() const noexcept {
    // The inverse of a rotation is its conjugate.
    return glm::mat4_cast(quat(glm::conjugate(orientation)));
}

mat4 Camera::projection(f32 aspect) const noexcept {
    return perspective_reverse_z(static_cast<f32>(vertical_fov), aspect, static_cast<f32>(near));
}

void FreeFlyController::attach(const Camera& camera) noexcept {
    const dvec3 forward = camera.forward();
    yaw_ = std::atan2(-forward.x, -forward.z);
    pitch_ = std::clamp(std::asin(std::clamp(forward.y, -1.0, 1.0)), -max_pitch, max_pitch);
}

void FreeFlyController::look_at(Camera& camera, const dvec3& target) noexcept {
    const dvec3 offset = target - camera.position;
    const f64 length = glm::length(offset);
    if (length < 1e-12) {
        return;
    }
    const dvec3 direction = offset / length;
    yaw_ = std::atan2(-direction.x, -direction.z);
    pitch_ = std::clamp(std::asin(std::clamp(direction.y, -1.0, 1.0)), -max_pitch, max_pitch);
    apply(camera);
}

void FreeFlyController::update(Camera& camera, const Controls& controls, f64 dt) noexcept {
    yaw_ -= static_cast<f64>(controls.look.x);
    yaw_ = std::remainder(yaw_, tau); // keep it in [-pi, pi]
    pitch_ = std::clamp(pitch_ + static_cast<f64>(controls.look.y), -max_pitch, max_pitch);
    apply(camera);

    const dvec3 move(controls.move);
    if (glm::length(move) > 0.0) {
        const dvec3 direction =
            camera.right() * move.x + camera.up() * move.y + camera.forward() * move.z;
        camera.position += direction * (speed * static_cast<f64>(controls.boost) * dt);
    }
}

void FreeFlyController::apply(Camera& camera) const noexcept {
    camera.orientation =
        glm::angleAxis(yaw_, dvec3(0.0, 1.0, 0.0)) * glm::angleAxis(pitch_, dvec3(1.0, 0.0, 0.0));
}

} // namespace plato::render
