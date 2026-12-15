// Math types (GLM) and the precision boundary between simulation and rendering.
//
// Rule: simulation state is double precision (dvec3, dquat). The GPU gets float,
// and only positions relative to the camera. GLM_FORCE_EXPLICIT_CTOR (set by CMake)
// makes every dvec3 -> vec3 conversion explicit, so precision is never lost silently.
#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <numbers>

#if !defined(GLM_FORCE_DEPTH_ZERO_TO_ONE) || !defined(GLM_FORCE_EXPLICIT_CTOR)
#error "Include GLM through plato::core so the engine-wide GLM settings apply"
#endif

namespace plato {

// Render-side (single precision)
using glm::ivec2;
using glm::ivec3;
using glm::ivec4;
using glm::mat3;
using glm::mat4;
using glm::quat;
using glm::uvec2;
using glm::uvec3;
using glm::vec2;
using glm::vec3;
using glm::vec4;

// Simulation-side (double precision)
using glm::dmat3;
using glm::dmat4;
using glm::dquat;
using glm::dvec2;
using glm::dvec3;
using glm::dvec4;

inline constexpr double pi = std::numbers::pi;
inline constexpr double tau = 2.0 * std::numbers::pi;

/// The one sanctioned way to hand a simulation position to the GPU: subtract the
/// camera position in double precision, then narrow the (small) difference to float.
[[nodiscard]] inline vec3 to_camera_relative(const dvec3& world_position,
                                             const dvec3& camera_position) noexcept {
    return vec3(world_position - camera_position);
}

} // namespace plato
