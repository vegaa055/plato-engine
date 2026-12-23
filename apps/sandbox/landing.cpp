#include "landing.hpp"

#include <plato/core/log.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/physics/bodies.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/terrain/surface_library.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <vector>

#include "scene.hpp"

namespace sandbox {

namespace {

std::string name_of(const ecs::Registry& registry, ecs::Entity entity) {
    const auto* name = registry.try_get<ecs::Name>(entity);
    return name != nullptr ? std::format("'{}'", name->value) : std::string("an entity");
}

Result<> place(ecs::World& world, ecs::Entity entity) {
    ecs::Registry& registry = world.registry();
    const OnGround at = registry.get<OnGround>(entity);
    if (auto valid = at.validate(); !valid) {
        return valid;
    }
    const ecs::Entity planet = ecs::parent_of(registry, entity);
    auto* collider =
        planet != ecs::null_entity ? registry.try_get<physics::GroundCollider>(planet) : nullptr;
    if (collider == nullptr) {
        return fail(ErrorCode::InvalidData, "its parent has no plato.GroundCollider");
    }
    const SceneServices& services = world.resources().get<SceneServices>();
    if (auto resolved = collider->terrain.resolve_now(*services.assets); !resolved) {
        return resolved;
    }
    const assets::AssetInfo* info = services.assets->find(collider->terrain.handle.id());
    const auto surface = services.surfaces->get(
        collider->terrain.name, collider->terrain.handle.version(), *collider->terrain,
        info != nullptr ? info->path : std::filesystem::path());
    if (!surface) {
        return std::unexpected(surface.error());
    }
    const f64 latitude = glm::radians(at.latitude);
    const f64 longitude = glm::radians(at.longitude);
    const f64 heading = glm::radians(at.heading);
    const dvec3 up(std::cos(latitude) * std::sin(longitude), std::sin(latitude),
                   std::cos(latitude) * std::cos(longitude));
    const dvec3 east(std::cos(longitude), 0.0, -std::sin(longitude));
    const dvec3 ahead = std::cos(heading) * glm::cross(up, east) + std::sin(heading) * east;
    const dmat3 axes(glm::cross(ahead, up), up, -ahead);

    ecs::Transform placed = registry.get_or_emplace<ecs::Transform>(entity);
    placed.position = up * ((*surface)->def().radius + (*surface)->height(up) + at.altitude);
    placed.rotation = glm::normalize(glm::quat_cast(axes));
    ecs::teleport(world, entity, placed);
    if (auto* body = registry.try_get<physics::RigidBody>(entity)) {
        body->velocity = axes * at.velocity;
    }
    registry.remove<OnGround>(entity);
    return {};
}

void autopilots(ecs::World& world, const ecs::SystemContext& /*context*/) {
    ecs::Registry& registry = world.registry();
    const auto& physics = world.resources().get<physics::PhysicsWorld>();
    const InputFocus& focus = world.resources().get<InputFocus>();
    assets::AssetRegistry& assets = *world.resources().get<SceneServices>().assets;
    for (auto [entity, pilot, controls, craft, body, transform] :
         registry
             .view<AutoLand, physics::CraftControls, physics::Craft, physics::RigidBody,
                   ecs::Transform>()
             .each()) {
        if (pilot.landed || focus.piloted == entity || !craft.def.ready() || !pilot.validate()) {
            continue;
        }
        const auto below =
            physics.ground_below(ecs::parent_of(registry, entity), transform.position);
        const auto assist = assets.load_now<physics::FlightAssistDef>(craft.def->assist.name);
        if (!below || !assist) {
            continue;
        }
        const f64 height = below->altitude - pilot.stands;
        const f64 falling = -glm::dot(body.velocity, below->up);
        const f64 wanted = std::clamp(std::sqrt(2.0 * pilot.deceleration * std::max(height, 0.0)),
                                      pilot.touchdown, pilot.fastest);
        if (height < 1.0 && falling < 0.3 * pilot.touchdown) {
            // Told to go down, and held up: it stands.
            pilot.landed = true;
            controls = {.assist_rotation = false, .assist_translation = false};
            PLATO_LOG_INFO("{} has landed", name_of(registry, entity));
            continue;
        }
        const dquat to_craft = glm::conjugate(transform.rotation);
        const dvec3 up = to_craft * below->up;
        controls.assist_translation = true;
        controls.assist_rotation = true;
        controls.translate = glm::clamp(-wanted * up / (*assist)->max_speed, -1.0, 1.0);
        // Half a turn's tilt a second towards upright.
        controls.rotate =
            glm::clamp(0.5 * glm::cross(dvec3(0.0, 1.0, 0.0), up) / (*assist)->max_rate, -1.0, 1.0);
    }
}

} // namespace

Result<> OnGround::validate() const {
    if (!(std::abs(latitude) <= 90.0) || !std::isfinite(longitude) || !std::isfinite(altitude) ||
        !std::isfinite(heading)) {
        return fail(ErrorCode::InvalidData,
                    "latitude must be -90 to 90 degrees, and the rest finite");
    }
    return {};
}

Result<> AutoLand::validate() const {
    if (!(stands > 0.0) || !(touchdown > 0.0) || !(fastest >= touchdown) || !(deceleration > 0.0)) {
        return fail(ErrorCode::InvalidData,
                    "stands, touchdown and deceleration must be positive, and fastest no less "
                    "than touchdown");
    }
    return {};
}

Result<> register_landing_types(reflect::TypeRegistry& types) {
    for (auto added :
         {types.add<OnGround>("sandbox.OnGround"), types.add<AutoLand>("sandbox.AutoLand")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

Result<> add_landing_components(ecs::ComponentTypes& components) {
    for (auto added : {components.add<OnGround>(), components.add<AutoLand>()}) {
        if (!added) {
            return added;
        }
    }
    return {};
}

Result<> place_on_ground(ecs::World& world) {
    std::vector<ecs::Entity> entities;
    for (const ecs::Entity entity : world.registry().view<OnGround>()) {
        entities.push_back(entity);
    }
    for (const ecs::Entity entity : entities) {
        if (auto placed = place(world, entity); !placed) {
            return fail(placed.error().code, "{}: its sandbox.OnGround: {}",
                        name_of(world.registry(), entity), placed.error().message);
        }
    }
    return {};
}

void add_landing_systems(ecs::Schedule& schedule) {
    // Loads a definition the first time: alone (no Access).
    schedule.add(ecs::Phase::Sim, "Autopilots", autopilots);
}

} // namespace sandbox
