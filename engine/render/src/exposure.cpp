#include "exposure.hpp"

#include <algorithm>
#include <cmath>

namespace plato::render {

std::optional<f32> metered_light(std::span<f32> luminances) {
    // What is no number, or below it, is no light.
    for (f32& l : luminances) {
        l = l > 0.0F ? std::min(l, 1e6F) : 0.0F;
    }
    const usize bright = luminances.size() / 250;
    if (luminances.empty()) {
        return std::nullopt;
    }
    const auto edge = luminances.end() - static_cast<std::ptrdiff_t>(bright) - 1;
    std::ranges::nth_element(luminances, edge);
    const f32 most = 8.0F * *edge;
    f64 light = 0.0;
    f64 sum = 0.0;
    for (const f32 l : luminances) {
        const auto counted = static_cast<f64>(std::min(l, most));
        if (counted > 0.0) {
            light += counted;
            sum += counted * std::log2(counted);
        }
    }
    // Less than one pixel in ten thousand would give at full light: nothing to go by.
    if (light < 1e-4 * static_cast<f64>(luminances.size())) {
        return std::nullopt;
    }
    return static_cast<f32>(sum / light);
}

f32 stops_for(f32 metered) noexcept {
    // 0.4 is what the sunlit half of an ordinary scene comes to at 0 stops.
    return std::log2(0.4F) - metered;
}

f32 ExposureControl::update(const Exposure& settings, std::optional<f32> metered,
                            f32 seconds) noexcept {
    if (!settings.automatic) {
        followed_.reset();
        stops_ = settings.stops;
        return stops_;
    }
    if (metered) {
        const f32 wanted = std::clamp(stops_for(*metered), settings.min_stops, settings.max_stops);
        if (!followed_ || settings.seconds <= 0.0F) {
            followed_ = wanted;
        } else {
            *followed_ += (wanted - *followed_) *
                          (1.0F - std::exp(-std::max(seconds, 0.0F) / settings.seconds));
        }
    }
    stops_ = settings.stops +
             followed_.value_or(std::clamp(0.0F, settings.min_stops, settings.max_stops));
    return stops_;
}

} // namespace plato::render
