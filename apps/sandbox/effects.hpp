// What is in space in the sandbox (ADR 0043): the air around planets, their rings, nebulae and
// engines' plumes, and what can come before the sun, gathered for the renderer each frame.
//
//   - sandbox.Atmosphere, sandbox.Rings and sandbox.Nebula name a definition (plato.Atmosphere,
//     plato.Rings, plato.Nebula) and go on the planet, or the nebula, itself: rings lie around
//     its y axis, as its poles do.
//   - Every plato.GravitySource with a radius can come before the sun, but the one with
//     sandbox.SunLight, which is the sun.
//   - Every firing thruster has a plume: its definition's, or one that suits its thrust.
#pragma once

#include <plato/assets/asset_ref.hpp>
#include <plato/core/result.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/world.hpp>
#include <plato/render/space.hpp>

#include <map>
#include <string>
#include <vector>

namespace plato::reflect {
class TypeRegistry;
}

namespace sandbox {

using namespace plato;

/// sandbox.Atmosphere (saved): the air around a planet.
struct Atmosphere {
    assets::AssetRef<render::AtmosphereDef> def;
    /// Of the ground, m. 0: that of its sandbox.Terrain, or else of its own or its parent's
    /// plato.GravitySource.
    f64 radius = 0.0;

    [[nodiscard]] Result<> validate() const;
};

/// sandbox.Rings (saved).
struct Rings {
    assets::AssetRef<render::RingsDef> def;
};

/// sandbox.Nebula (saved).
struct Nebula {
    assets::AssetRef<render::NebulaDef> def;
    f64 radius = 1e17; ///< m: ten light years

    [[nodiscard]] Result<> validate() const;
};

/// This frame's, for the renderer (a resource).
struct SpaceEffects {
    render::SpaceBall sun;
    std::vector<render::SpaceBall> balls;
    std::vector<render::AtmosphereView> atmospheres;
    std::vector<render::RingsView> rings;
    std::vector<render::NebulaView> nebulae;
    std::vector<render::PlumeView> plumes;
    std::map<std::string, assets::AssetHandle<render::PlumeDef>, std::less<>> plume_defs;

    [[nodiscard]] render::SpaceView view() const {
        return {.sun = sun,
                .balls = balls,
                .atmospheres = atmospheres,
                .rings = rings,
                .nebulae = nebulae,
                .plumes = plumes};
    }
};

/// A plume for a thruster of `thrust` N whose definition names none.
[[nodiscard]] render::PlumeDef plume_for(f64 thrust) noexcept;

Result<> register_effect_types(reflect::TypeRegistry& types);
Result<> add_effect_components(ecs::ComponentTypes& components);
void init_effects(ecs::World& world);
/// "Space effects" (Extract). Rendering only.
void add_effect_systems(ecs::Schedule& schedule);

} // namespace sandbox
