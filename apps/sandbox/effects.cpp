#include "effects.hpp"

#include <plato/core/log.hpp>
#include <plato/core/profile.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/physics/bodies.hpp>
#include <plato/physics/craft.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/nbody.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include "scene.hpp"
#include "terrain.hpp"

namespace sandbox {

namespace {

/// Loads what `ref` names the first time; false while there is nothing to show.
template <typename Def>
bool ready(assets::AssetRef<Def>& ref, assets::AssetRegistry& assets) {
    if (!ref.handle.valid() && !ref.name.empty()) {
        if (auto resolved = ref.resolve_now(assets); !resolved) {
            PLATO_LOG_ERROR("{}: {}", ref.name, resolved.error());
            ref.name.clear(); // once, not every frame
        }
    }
    return ref.handle.ready();
}

f64 ground_radius(const ecs::World& world, ecs::Entity entity, f64 given) {
    if (given > 0.0) {
        return given;
    }
    if (const f64 terrain = terrain_radius(world, entity); terrain > 0.0) {
        return terrain;
    }
    const ecs::Registry& registry = world.registry();
    for (const ecs::Entity body : {entity, ecs::parent_of(registry, entity)}) {
        const auto* source =
            body != ecs::null_entity ? registry.try_get<sim::GravitySource>(body) : nullptr;
        if (source != nullptr && source->radius > 0.0) {
            return source->radius;
        }
    }
    return 0.0;
}

/// Of the air at `position`, in Earth's at sea level: by how thick it is.
f32 pressure_at(const SpaceEffects& effects, const dvec3& position) {
    f64 pressure = 0.0;
    for (const render::AtmosphereView& air : effects.atmospheres) {
        const f64 altitude = std::max(glm::length(position - air.position) - air.radius, 0.0);
        if (altitude < static_cast<f64>(air.def->height)) {
            constexpr f64 earth = 13.558e-6; // of green light, scattered in a metre
            pressure += static_cast<f64>(air.def->rayleigh.y) / earth *
                        std::exp(-altitude / static_cast<f64>(air.def->rayleigh_height));
        }
    }
    return static_cast<f32>(std::min(pressure, 1.0));
}

const render::PlumeDef* named_plume(SpaceEffects& effects, assets::AssetRegistry& assets,
                                    const std::string& name) {
    if (name.empty()) {
        return nullptr;
    }
    auto found = effects.plume_defs.find(name);
    if (found == effects.plume_defs.end()) {
        auto loaded = assets.load_now<render::PlumeDef>(name);
        if (!loaded) {
            PLATO_LOG_ERROR("Plume {}: {}", name, loaded.error());
        }
        found = effects.plume_defs
                    .emplace(name,
                             loaded ? std::move(*loaded) : assets::AssetHandle<render::PlumeDef>{})
                    .first;
    }
    return found->second.ready() ? &*found->second : nullptr;
}

void gather_plumes(ecs::World& world, const ecs::SystemContext& context, SpaceEffects& effects,
                   assets::AssetRegistry& assets) {
    const auto* physics = world.resources().find<physics::PhysicsWorld>();
    if (physics == nullptr) {
        return;
    }
    const RenderFrame& render_frame = world.resources().get<RenderFrame>();
    const ecs::Registry& registry = world.registry();
    // Of the seconds only what is left of a thousand: a float's steps stay small.
    const auto phase = static_cast<f32>(std::fmod(context.time, 1000.0));
    f32 number = 0.0F;
    for (auto [entity, craft] : registry.view<physics::Craft>().each()) {
        const auto status = physics->craft_of(entity);
        if (!status || !craft.def.handle.ready()) {
            continue;
        }
        const physics::CraftDef& def = *craft.def;
        const ecs::Transform at = render_frame.place(
            registry, entity, ecs::interpolated_world_transform(registry, entity, context.alpha));
        const usize count = std::min(def.thrusters.size(), status->thrusts.size());
        for (usize i = 0; i < count; ++i) {
            const f64 thrust = status->thrusts[i];
            number += 1.0F;
            if (thrust < 1.0) {
                continue;
            }
            const physics::ThrusterMount& mount = def.thrusters[i];
            const auto kind = assets.load_now<physics::ThrusterDef>(mount.def.name);
            const f64 full = kind ? std::max((*kind)->thrust, thrust) : thrust;
            const render::PlumeDef* named =
                kind ? named_plume(effects, assets, (*kind)->plume) : nullptr;
            const dvec3 from = ecs::transform_point(at, mount.position);
            effects.plumes.push_back({.def = named != nullptr ? *named : plume_for(full),
                                      .position = from,
                                      .direction = at.rotation * -glm::normalize(mount.direction),
                                      .throttle = static_cast<f32>(thrust / full),
                                      .pressure = pressure_at(effects, from),
                                      .phase = phase + 7.0F * number});
        }
    }
}

void space_effects(ecs::World& world, const ecs::SystemContext& context) {
    PLATO_PROFILE_ZONE("Space effects");
    auto& effects = world.resources().get<SpaceEffects>();
    effects.sun = {};
    effects.balls.clear();
    effects.atmospheres.clear();
    effects.rings.clear();
    effects.nebulae.clear();
    effects.plumes.clear();
    if (!world.resources().get<DebugView>().effects) {
        return;
    }
    assets::AssetRegistry& assets = *world.resources().get<SceneServices>().assets;
    const RenderFrame& render_frame = world.resources().get<RenderFrame>();
    ecs::Registry& registry = world.registry();
    for (auto [entity, source, latest] :
         registry.view<sim::GravitySource, ecs::WorldTransform>().each()) {
        if (!(source.radius > 0.0)) {
            continue;
        }
        const render::SpaceBall ball{
            .position = planet_place(registry, render_frame, entity, context.alpha).position,
            .radius = source.radius};
        const auto* light = registry.try_get<SunLight>(entity);
        if (light == nullptr) {
            effects.balls.push_back(ball);
        } else if (light->enabled && !(effects.sun.radius > 0.0)) {
            effects.sun = ball;
        }
    }
    for (auto [entity, air] : registry.view<Atmosphere>().each()) {
        const f64 radius = ready(air.def, assets) ? ground_radius(world, entity, air.radius) : 0.0;
        if (radius > 0.0) {
            effects.atmospheres.push_back(
                {.def = &*air.def.handle,
                 .position = planet_place(registry, render_frame, entity, context.alpha).position,
                 .radius = radius,
                 .smooth = terrain_radius(world, entity) == 0.0});
        }
    }
    for (auto [entity, rings] : registry.view<Rings>().each()) {
        if (ready(rings.def, assets)) {
            const ecs::Transform at = planet_place(registry, render_frame, entity, context.alpha);
            effects.rings.push_back({.def = &*rings.def.handle,
                                     .position = at.position,
                                     .axis = at.rotation * dvec3(0.0, 1.0, 0.0)});
        }
    }
    for (auto [entity, nebula] : registry.view<Nebula>().each()) {
        if (ready(nebula.def, assets)) {
            const ecs::Transform at = planet_place(registry, render_frame, entity, context.alpha);
            effects.nebulae.push_back({.def = &*nebula.def.handle,
                                       .position = at.position,
                                       .orientation = at.rotation,
                                       .radius = nebula.radius});
        }
    }
    gather_plumes(world, context, effects, assets);
}

} // namespace

Result<> Atmosphere::validate() const {
    if (!(radius >= 0.0) || !std::isfinite(radius)) {
        return fail(ErrorCode::InvalidData, "radius must not be negative, not {}", radius);
    }
    return {};
}

Result<> Nebula::validate() const {
    if (!(radius > 0.0) || !(radius <= 1e25)) {
        return fail(ErrorCode::InvalidData, "radius must be above 0 and at most 1e25 m, not {}",
                    radius);
    }
    return {};
}

render::PlumeDef plume_for(f64 thrust) noexcept {
    const f64 size = std::sqrt(std::max(thrust, 1.0));
    render::PlumeDef plume{.nozzle = static_cast<f32>(std::clamp(0.0011 * size, 0.01, 5.0)),
                           .length = static_cast<f32>(std::clamp(size / 17.0, 0.3, 200.0))};
    if (thrust < 3000.0) {
        // A small thruster's gas is thin, and colder.
        plume.core_color = {0.85F, 0.9F, 1.0F};
        plume.edge_color = {0.45F, 0.55F, 0.8F};
        plume.brightness = 0.8F;
        plume.spread = 0.3F;
    }
    return plume;
}

Result<> register_effect_types(reflect::TypeRegistry& types) {
    for (auto added : {types.add<Atmosphere>("sandbox.Atmosphere"),
                       types.add<Rings>("sandbox.Rings"), types.add<Nebula>("sandbox.Nebula")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

Result<> add_effect_components(ecs::ComponentTypes& components) {
    for (auto added :
         {components.add<Atmosphere>(), components.add<Rings>(), components.add<Nebula>()}) {
        if (!added) {
            return added;
        }
    }
    return {};
}

void init_effects(ecs::World& world) {
    world.resources().emplace<SpaceEffects>();
}

void add_effect_systems(ecs::Schedule& schedule) {
    schedule.add(ecs::Phase::Extract, "Space effects", space_effects); // it loads assets: alone
}

} // namespace sandbox
