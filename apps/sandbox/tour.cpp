#include "tour.hpp"

#include <plato/reflect/registry.hpp>
#include <plato/render/camera_path.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace sandbox {
namespace {

f64 smoothstep(f64 x) {
    const f64 t = std::clamp(x, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

/// The camera's axes at a stop, in its frame's.
dquat facing(const TourStop& stop) {
    return glm::angleAxis(glm::radians(-stop.heading), dvec3(0.0, 1.0, 0.0)) *
           glm::angleAxis(glm::radians(stop.pitch), dvec3(1.0, 0.0, 0.0));
}

Result<ecs::Entity> frame_named(const sim::Frames& frames, const std::string& name) {
    if (name.empty()) {
        return ecs::Entity{ecs::null_entity};
    }
    for (const ecs::Entity frame : frames.entities()) {
        if (frames.name(frame) == name) {
            return frame;
        }
    }
    return fail(ErrorCode::NotFound, "no reference frame named '{}'", name);
}

} // namespace

Result<> TourDef::validate() const {
    if (stages.empty()) {
        return fail(ErrorCode::InvalidData, "a tour needs a stage");
    }
    for (usize s = 0; s < stages.size(); ++s) {
        const TourStage& stage = stages[s];
        if (stage.scenario.empty() || stage.stops.size() < 2 || stage.stops[0].at != 0.0) {
            return fail(ErrorCode::InvalidData,
                        "stages[{}] needs a scenario and two stops, the first at 0", s);
        }
        if (!(stage.fade_in >= 0.0) || !(stage.fade_out >= 0.0)) {
            return fail(ErrorCode::InvalidData, "stages[{}]: a fade must not be negative", s);
        }
        for (usize i = 0; i < stage.stops.size(); ++i) {
            const TourStop& stop = stage.stops[i];
            if (!std::isfinite(stop.at) || (i > 0 && !(stop.at > stage.stops[i - 1].at))) {
                return fail(ErrorCode::InvalidData, "stages[{}].stops[{}]: at must rise", s, i);
            }
            if (!(stop.distance > 0.0 && stop.distance < 1e30) ||
                !(stop.time_scale > 0.0 && stop.time_scale < 1e9) ||
                !(std::abs(stop.pitch) <= 89.0) || !std::isfinite(stop.heading)) {
                return fail(ErrorCode::InvalidData,
                            "stages[{}].stops[{}]: distance and time_scale above 0, pitch -89 "
                            "to 89",
                            s, i);
            }
        }
    }
    return {};
}

Result<> register_tour_types(reflect::TypeRegistry& types) {
    if (auto added = types.add<TourDef>("sandbox.Tour"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    return {};
}

bool Tour::advance(f64 seconds) {
    time_ += seconds;
    const f64 end = stage().stops.back().at;
    if (time_ < end || stage_ + 1 >= def_->stages.size()) {
        return false;
    }
    time_ -= end;
    ++stage_;
    return true;
}

const TourStage& Tour::stage() const {
    // The file may have been edited since, down to fewer.
    return def_->stages[std::min(stage_, def_->stages.size() - 1)];
}

Tour::Leg Tour::leg() const {
    const std::vector<TourStop>& stops = stage().stops;
    usize i = 0;
    while (i + 2 < stops.size() && time_ >= stops[i + 1].at) {
        ++i;
    }
    return {.from = &stops[i],
            .to = &stops[i + 1],
            .done = std::clamp((time_ - stops[i].at) / (stops[i + 1].at - stops[i].at), 0.0, 1.0)};
}

f64 Tour::time_scale() const {
    const Leg now = leg();
    return now.from->time_scale *
           std::pow(now.to->time_scale / now.from->time_scale, smoothstep(now.done));
}

f32 Tour::fade() const {
    const TourStage& now = stage();
    f64 light = 1.0;
    if (now.fade_in > 0.0) {
        light = std::min(light, time_ / now.fade_in);
    }
    if (now.fade_out > 0.0) {
        light = std::min(light, (now.stops.back().at - time_) / now.fade_out);
    }
    return static_cast<f32>(1.0 - smoothstep(light));
}

const std::string& Tour::caption() const {
    const Leg now = leg();
    return now.done >= 1.0 ? now.to->caption : now.from->caption;
}

Result<Tour::View> Tour::view(const sim::Frames& frames) const {
    const Leg now = leg();
    const auto from = frame_named(frames, now.from->frame);
    const auto to = frame_named(frames, now.to->frame);
    if (!from || !to) {
        return std::unexpected(!from ? from.error() : to.error());
    }
    std::vector<f64> times;
    std::vector<f64> scales; // logarithms: a zoom at a steady pace is a straight line
    for (const TourStop& stop : stage().stops) {
        times.push_back(stop.at);
        scales.push_back(std::log(stop.distance));
    }
    const f64 distance = std::exp(render::smooth_curve(times, scales, time_));
    const f64 turn = smoothstep(now.done);

    // Measured in the frame of the nearer stop, for the precision there.
    const f64 share = render::zoom_share(now.from->distance, now.to->distance, distance, turn);
    const ecs::Entity frame = share < 0.5 ? *from : *to;
    const auto seen = [&](const TourStop& stop, ecs::Entity in) {
        return render::ZoomView{
            .target = frames.point(stop.look_at, in, frame),
            .orientation = frames.tree().orientation(facing(stop), frames.id(in), frames.id(frame)),
            .distance = stop.distance};
    };
    const render::ZoomView view =
        render::zoom_between(seen(*now.from, *from), seen(*now.to, *to), distance, turn);
    return View{.frame = frame,
                .position = view.eye(),
                .orientation = view.orientation,
                .distance = distance};
}

std::string length_text(f64 metres) {
    constexpr f64 au = 1.495978707e11;
    if (metres < 1.0) {
        return metres < 0.01 ? std::format("{:.1f} mm", metres * 1e3)
                             : std::format("{:.0f} cm", metres * 1e2);
    }
    if (metres < 1e3) {
        return std::format("{:.{}f} m", metres, metres < 10.0 ? 1 : 0);
    }
    if (metres < 0.1 * au) {
        const f64 km = metres / 1e3;
        return km < 1e6 ? std::format("{:.{}f} km", km, km < 10.0 ? 1 : 0)
                        : std::format("{:.1f} million km", km / 1e6);
    }
    return std::format("{:.{}f} AU", metres / au, metres < 10.0 * au ? 1 : 0);
}

} // namespace sandbox
