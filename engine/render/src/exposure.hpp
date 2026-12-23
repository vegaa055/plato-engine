// Exposure: how much light the picture is taken with. Internal to plato::render.
//
// The film pass copies a small version of the scene's light back to the CPU (a few thousand
// pixels), which meters it here, a frame or two late, and follows it. So all of the choosing
// is plain C++, tested without a GPU.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/types.hpp>
#include <plato/render/environment.hpp>

#include <optional>
#include <span>
#include <vector>

namespace plato::render {

/// The luminance of linear RGB (Rec. 709).
[[nodiscard]] constexpr f32 luminance(const vec3& c) noexcept {
    return 0.2126F * c.r + 0.7152F * c.g + 0.0722F * c.b;
}

/// How bright what is lit in a picture is: the mean of log2 of its pixels' luminance, each
/// counted by its light, so that a planet counts and the black around it does not. The
/// brightest few (1 in 250: the sun's disc, glints) count as at most eight times the next, so
/// that a sun in view darkens the picture and a distant one hardly does. Nothing for a picture with
/// next to no light in it. Puts `luminances` in another order.
[[nodiscard]] std::optional<f32> metered_light(std::span<f32> luminances);

/// The stops that would bring light metered so to a middle brightness.
[[nodiscard]] f32 stops_for(f32 metered) noexcept;

/// The exposure from frame to frame.
class ExposureControl {
public:
    /// A frame `seconds` after the last one. `metered`: metered_light() of a recent picture,
    /// if there is one. Returns the stops to take this frame's picture with.
    f32 update(const Exposure& settings, std::optional<f32> metered, f32 seconds) noexcept;
    [[nodiscard]] f32 stops() const noexcept { return stops_; }
    /// Take the next metering at once instead of coming to it: after a cut.
    void cut() noexcept { followed_.reset(); }

private:
    std::optional<f32> followed_; ///< the automatic part
    f32 stops_ = 0.0F;
};

} // namespace plato::render
