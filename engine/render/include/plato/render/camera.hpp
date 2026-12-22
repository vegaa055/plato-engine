// Camera: where the picture is taken from, in double precision like the simulation.
//
// The camera is an observer: it is not simulation state, and moving it never changes
// what is simulated. Rendering is camera-relative: the view matrix holds only the
// camera's rotation, and every object's position has the camera's subtracted in
// double precision first (to_camera_relative). So the GPU's floats stay small and
// exact near the camera, however far from the origin it is.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>

namespace plato::render {

struct Camera {
    dvec3 position{0.0};
    /// Local axes: -z forward, +y up, +x right.
    dquat orientation{1.0, 0.0, 0.0, 0.0};
    f64 vertical_fov = glm::radians(60.0);
    /// Closest visible distance (metres). With reverse-Z in floats and no far plane it only
    /// scales the depths: smaller costs distant objects no precision (ADR 0036).
    f64 near = 1e-4;

    [[nodiscard]] dvec3 forward() const noexcept { return orientation * dvec3(0.0, 0.0, -1.0); }
    [[nodiscard]] dvec3 right() const noexcept { return orientation * dvec3(1.0, 0.0, 0.0); }
    [[nodiscard]] dvec3 up() const noexcept { return orientation * dvec3(0.0, 1.0, 0.0); }

    /// World-to-view rotation, for camera-relative positions (no translation).
    [[nodiscard]] mat4 view_rotation() const noexcept;
    /// Reverse-Z, infinite far plane (perspective_reverse_z).
    [[nodiscard]] mat4 projection(f32 aspect) const noexcept;
};

/// Mouse-look and fly controls, with an "up" (+y, unless set_up says otherwise) so the
/// horizon stays level.
/// Knows nothing about devices: the caller turns input into a Controls value.
class FreeFlyController {
public:
    struct Controls {
        /// -1..1 per axis: x right, y up, z forward (in the camera's frame).
        vec3 move{0.0F};
        /// Radians this frame: x turns right, y tilts up.
        vec2 look{0.0F};
        /// Multiplies the speed (e.g. 4 while a "fast" key is held).
        f32 boost = 1.0F;
    };

    /// Metres per second at boost 1.
    f64 speed = 10.0;

    /// Take `camera`'s current direction as the starting yaw and pitch.
    void attach(const Camera& camera) noexcept;
    /// Changes which way is up, as when flying round a planet. `carry`: the view turns with
    /// it, so what was level stays level; otherwise it keeps looking where it looks, and
    /// only rolls.
    void set_up(Camera& camera, const dvec3& up, bool carry) noexcept;
    [[nodiscard]] dvec3 up() const noexcept { return base_ * dvec3(0.0, 1.0, 0.0); }
    /// Turn to face `target`.
    void look_at(Camera& camera, const dvec3& target) noexcept;
    /// Apply one frame of controls (real time: the camera flies even when paused).
    void update(Camera& camera, const Controls& controls, f64 dt) noexcept;

    [[nodiscard]] f64 yaw() const noexcept { return yaw_; }
    [[nodiscard]] f64 pitch() const noexcept { return pitch_; }

    /// Pitch stops short of straight up or down, where "up" stops meaning anything.
    static constexpr f64 max_pitch = glm::radians(89.0);

private:
    void apply(Camera& camera) const noexcept;

    dquat base_{1.0, 0.0, 0.0, 0.0}; ///< the axes yaw and pitch are measured in: +y is up
    f64 yaw_ = 0.0;                  ///< About up; 0 looks down -z, positive turns left.
    f64 pitch_ = 0.0;                ///< Positive looks up.
};

} // namespace plato::render
