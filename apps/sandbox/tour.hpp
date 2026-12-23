// Tours (ADR 0038): the camera flown along a path laid down in a file, over any range of
// distances and from one scenario into the next.
//
//   { "$type": "sandbox.Tour@1", "$id": "sandbox.tours.example",
//     "stages": [
//       { "scenario": "scenarios.real_solar_system", "fade_out": 2,
//         "stops": [
//           { "at": 0, "frame": "Earth", "distance": 2e7, "pitch": -20, "caption": "Earth" },
//           { "at": 12, "frame": "solar system", "distance": 1e13, "pitch": -40,
//             "time_scale": 1e6 } ] } ] }
//
// Between two stops the distance goes evenly in powers of ten, and what is looked at moves
// over as the distance grows (render/camera_path.hpp).
#pragma once

#include <plato/assets/asset_registry.hpp>
#include <plato/core/result.hpp>
#include <plato/ecs/world.hpp>
#include <plato/sim/frames.hpp>

#include <string>
#include <vector>

namespace plato::reflect {
class TypeRegistry;
}

namespace sandbox {

using namespace plato;

/// Where the camera is at one moment of a stage.
struct TourStop {
    f64 at = 0.0;         ///< s of real time from the stage's start
    std::string frame;    ///< the reference frame it looks at, by name; empty: the world's
    dvec3 look_at{0.0};   ///< the point there it looks at
    f64 distance = 1.0;   ///< m from it
    f64 heading = 0.0;    ///< degrees, about the frame's +y: 0 looks along -z, 90 along +x
    f64 pitch = 0.0;      ///< degrees up
    f64 time_scale = 1.0; ///< simulated seconds a second
    std::string caption;  ///< shown from here on, until the next stop's
};

/// One scenario of a tour.
struct TourStage {
    std::string scenario; ///< a plato.Scenario's name
    f64 fade_in = 0.0;    ///< s from black at its start
    f64 fade_out = 0.0;   ///< s to black at its end
    bool today = false;   ///< it starts at this moment's date, unless --date gives another
    bool measured = true; ///< show the distance with the caption
    std::vector<TourStop> stops;
};

/// sandbox.Tour@1.
struct TourDef {
    std::vector<TourStage> stages;

    /// At least a stage, each with a scenario and stops at rising times from 0.
    [[nodiscard]] Result<> validate() const;
};

[[nodiscard]] Result<> register_tour_types(reflect::TypeRegistry& types);

/// A tour under way.
class Tour {
public:
    explicit Tour(assets::AssetHandle<TourDef> def)
        : def_(std::move(def)) {}

    /// Goes on by `seconds`. True: into another stage, whose scenario is to be loaded. Past the
    /// last stop the camera stays where it is.
    [[nodiscard]] bool advance(f64 seconds);

    [[nodiscard]] const TourStage& stage() const;
    [[nodiscard]] f64 time_scale() const;
    [[nodiscard]] f32 fade() const; ///< 0: none, 1: black
    [[nodiscard]] const std::string& caption() const;

    struct View {
        ecs::Entity frame = ecs::null_entity; ///< what the rest is measured in
        dvec3 position{0.0};
        dquat orientation{1.0, 0.0, 0.0, 0.0};
        f64 distance = 0.0; ///< from what it looks at
    };
    /// Where the camera is now, the frames being where `frames` has them. Fails if one the
    /// stage names is not there.
    [[nodiscard]] Result<View> view(const sim::Frames& frames) const;

private:
    /// The stops before and after now, and how far it is between them (0-1).
    struct Leg {
        const TourStop* from;
        const TourStop* to;
        f64 done;
    };
    [[nodiscard]] Leg leg() const;

    assets::AssetHandle<TourDef> def_;
    usize stage_ = 0;
    f64 time_ = 0.0; ///< s into the stage
};

/// A length as people read it: "3.2 mm", "408 km", "1.52 AU".
[[nodiscard]] std::string length_text(f64 metres);

} // namespace sandbox
