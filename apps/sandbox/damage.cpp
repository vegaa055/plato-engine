#include "damage.hpp"

#include <plato/core/log.hpp>
#include <plato/ecs/events.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/physics/bodies.hpp>
#include <plato/reflect/registry.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

#include "scene.hpp"
#include "voxels.hpp"
#include <imgui.h>

namespace sandbox {

namespace {

constexpr u32 most_debris = 8;
constexpr f64 debris_size = 0.3; ///< m, the prefab's scale

/// Starts loading the debris prefab, once.
void ask_for_debris(ecs::World& world, DamageState& state) {
    if (state.asked) {
        return;
    }
    state.asked = true;
    const SceneServices& services = world.resources().get<SceneServices>();
    if (auto loaded = services.assets->load<ecs::PrefabDef>("sandbox.prefabs.debris")) {
        state.debris = std::move(*loaded);
    } else {
        PLATO_LOG_WARN("No debris: {}", loaded.error());
    }
}

/// Throws `count` pieces of debris out of a crater of `radius` m at `point`, along
/// `out`, of colour `tint`, in `frame`'s space. Returns how many it threw (none while
/// the prefab loads, or if it failed to).
u32 throw_debris(const ecs::SystemContext& context, DamageState& state,
                 const physics::Impact& impact, const dvec3& out, f64 radius, u32 count,
                 vec3 tint) {
    if (!state.debris.ready()) {
        return 0;
    }
    // Perpendicular to out, to spread them across the crater.
    const dvec3 side =
        glm::normalize(glm::cross(out, std::abs(out.x) < 0.9 ? dvec3(1, 0, 0) : dvec3(0, 1, 0)));
    const dvec3 other = glm::cross(out, side);
    for (u32 i = 0; i < count; ++i) {
        const f64 angle = state.random.uniform(0.0, 2.0 * std::numbers::pi);
        const dvec3 across = std::cos(angle) * side + std::sin(angle) * other;
        const dvec3 position = impact.point + out * (radius + debris_size * (1.2 + 1.5 * i)) +
                               across * radius * state.random.uniform(0.0, 0.5);
        const dvec3 direction = glm::normalize(out + across * state.random.uniform(0.2, 0.8));
        const dvec3 velocity = direction * (0.5 + impact.speed * state.random.uniform(0.15, 0.4));
        const dvec3 spin = state.random.unit_vector() * state.random.uniform(0.5, 3.0);
        const f64 lifetime = state.random.uniform(10.0, 14.0);
        const f64 energy = impact.energy;
        const ecs::Entity frame = impact.frame;
        // Spawned once the system is done (structural changes wait for the commands).
        context.commands().push([=, prefab = state.debris](ecs::World& w) {
            const SceneServices& services = w.resources().get<SceneServices>();
            if (frame != ecs::null_entity && !w.alive(frame)) {
                return;
            }
            auto made = ecs::spawn_prefab(w, *prefab, services.spawn_context(), frame);
            if (!made) {
                PLATO_LOG_ERROR("Could not throw debris: {}", made.error());
                return;
            }
            ecs::Registry& registry = w.registry();
            ecs::Transform placed = registry.get_or_emplace<ecs::Transform>(*made);
            placed.position = position;
            ecs::teleport(w, *made, placed);
            if (auto* body = registry.try_get<physics::RigidBody>(*made)) {
                body->velocity = velocity;
                body->angular_velocity = spin;
            }
            if (auto* model = registry.try_get<Model>(*made)) {
                model->tint = tint;
            }
            registry.emplace_or_replace<Lifetime>(*made, Lifetime{.seconds = lifetime});
            registry.emplace_or_replace<Debris>(*made, Debris{.energy = energy});
        });
    }
    state.debris_thrown += count;
    return count;
}

/// Carves a crater where `impact` struck the voxel body `entity`; `out` points out of it.
void crater(ecs::World& world, const ecs::SystemContext& context, DamageState& state,
            const physics::Impact& impact, ecs::Entity entity, const dvec3& out) {
    ecs::Registry& registry = world.registry();
    auto& body = registry.get<VoxelBody>(entity);
    if (body.version == 0 || !body.def.ready()) {
        return; // not generated yet
    }
    // The impact is in its frame's space, which is the body's parent's: its transform's.
    const ecs::Transform& at = registry.get<ecs::Transform>(entity);
    voxel::VoxelVolume& volume = *body.volume;
    const f64 size = volume.voxel_size();
    const dquat inverse = glm::inverse(at.rotation);
    const dvec3 hit = inverse * (impact.point - at.position) / at.scale / size;
    const dvec3 inward = glm::normalize(inverse * -out / at.scale);
    // The voxel struck: the first solid one just inside.
    voxel::VoxelId id = voxel::empty_voxel;
    for (const f64 depth : {0.5, 1.0, 1.5, 2.0}) {
        const dvec3 inside = hit + inward * depth;
        id = volume.get(ivec3(glm::floor(inside)));
        if (id != voxel::empty_voxel) {
            break;
        }
    }
    const auto& types = body.def->types;
    if (id == voxel::empty_voxel || id > types.size()) {
        return;
    }
    const voxel::VoxelType& type = types[id - 1];
    const f64 stretch = at.scale.x * at.scale.y * at.scale.z;
    const f64 voxel_volume = size * size * size * stretch; // m^3
    const f64 broken = impact.energy / type.strength;      // m^3
    if (broken < voxel_volume) {
        return; // not enough to break one voxel loose
    }
    // A bowl: the sphere sunk half its radius below the point, so that most of what it
    // takes is solid.
    const f64 radius = std::cbrt(3.0 * broken / (4.0 * std::numbers::pi)); // m
    const f64 voxels = radius / (size * std::cbrt(stretch));
    const u32 carved = volume.fill_sphere(hit + inward * 0.5 * voxels, voxels, voxel::empty_voxel);
    if (carved == 0) {
        return;
    }
    volume.prune();
    ++state.craters;
    ++world.resources().get<VoxelRendering>().edits;
    const u32 thrown = throw_debris(context, state, impact, out, radius,
                                    std::clamp(carved / 8, 1U, most_debris), type.color);
    PLATO_LOG_INFO("Impact of {:.0f} J at {:.1f} m/s: a crater {:.2f} m across in the {} of {}: "
                   "{} voxels, {} thrown out",
                   impact.energy, impact.speed, 2.0 * radius, type.name, body.name, carved, thrown);
}

/// Takes `energy` off `entity`'s hull, if it has one.
void wear(ecs::World& world, const ecs::SystemContext& context, ecs::Entity entity, f64 energy) {
    ecs::Registry& registry = world.registry();
    auto* hull = registry.try_get<Hull>(entity);
    if (hull == nullptr || hull->integrity <= 0.0) {
        return;
    }
    const f64 before = hull->integrity;
    hull->integrity = std::max(0.0, before - energy / hull->strength);
    const std::string name = registry.all_of<ecs::Name>(entity)
                                 ? registry.get<ecs::Name>(entity).value
                                 : std::string("an entity");
    if (hull->integrity == 0.0) {
        PLATO_LOG_WARN("The hull of {} broke ({:.0f} J): its controls are dead", name, energy);
        if (registry.all_of<physics::CraftControls>(entity)) {
            context.commands().remove<physics::CraftControls>(entity);
        }
    } else if (before - hull->integrity >= 0.01) {
        PLATO_LOG_INFO("The hull of {} took {:.0f} J: {:.0f}% left", name, energy,
                       100.0 * hull->integrity);
    }
}

void impacts(ecs::World& world, const ecs::SystemContext& context) {
    DamageState& state = world.resources().get<DamageState>();
    ask_for_debris(world, state); // in the background, ready before it is needed
    ecs::Registry& registry = world.registry();
    for (const physics::Impact& impact : ecs::read_events<physics::Impact>(world, context)) {
        ++state.impacts;
        state.hardest = std::max(state.hardest, impact.energy);
        const bool debris = registry.all_of<Debris>(impact.a) || registry.all_of<Debris>(impact.b);
        // The normal points from a to b: out of a, into b.
        for (const auto& [entity, out] :
             {std::pair(impact.a, impact.normal), std::pair(impact.b, -impact.normal)}) {
            if (!registry.valid(entity)) {
                continue;
            }
            if (!debris && registry.all_of<VoxelBody, Voxels>(entity)) {
                crater(world, context, state, impact, entity, out);
            }
            wear(world, context, entity, impact.energy);
        }
    }
}

} // namespace

Result<> register_damage_types(reflect::TypeRegistry& types) {
    for (auto added : {types.add<Hull>("sandbox.Hull"), types.add<Debris>("sandbox.Debris")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

Result<> add_damage_components(ecs::ComponentTypes& components) {
    for (auto added : {components.add<Hull>(), components.add<Debris>()}) {
        if (!added) {
            return added;
        }
    }
    return {};
}

void init_damage(ecs::World& world) {
    world.resources().emplace<DamageState>();
}

void add_damage_systems(ecs::Schedule& schedule) {
    // Edits voxels, loads a prefab and spawns: runs alone (no Access).
    schedule.add(ecs::Phase::PostSim, "Impacts", impacts);
}

void damage_stats_ui(ecs::World& world) {
    const DamageState& state = world.resources().get<DamageState>();
    ImGui::Text("Impacts: %u (hardest %.0f J); craters %u, debris %u", state.impacts, state.hardest,
                state.craters, state.debris_thrown);
}

} // namespace sandbox
