#include <plato/core/random.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/cluster.hpp>
#include <plato/sim/nbody.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <string>

namespace plato::sim {

namespace {

std::string describe(const ecs::Registry& registry, ecs::Entity entity) {
    if (const auto* name = registry.try_get<ecs::Name>(entity)) {
        return std::format("'{}'", name->value);
    }
    return std::format("entity {}", static_cast<u32>(entity));
}

/// A new entity with a copy of each of `pattern`'s saved components, but its key.
ecs::Entity copy_entity(ecs::World& world, ecs::Entity pattern,
                        const ecs::ComponentTypes& components) {
    ecs::Registry& registry = world.registry();
    const ecs::Entity copy = world.create();
    for (const auto& type : components.all()) {
        if (type->has(registry, pattern) && type->info->name != "plato.Key") {
            auto* storage = registry.storage(type->storage_id);
            storage->push(copy, storage->value(pattern));
        }
    }
    return copy;
}

} // namespace

Result<> InitialCluster::validate() const {
    if (bodies < 1 || bodies > max_cluster_bodies) {
        return fail(ErrorCode::InvalidData, "bodies must be 1 to {}, not {}", max_cluster_bodies,
                    bodies);
    }
    if (!(gm > 0.0) || !std::isfinite(gm)) {
        return fail(ErrorCode::InvalidData, "gm must be above 0 m^3/s^2, not {}", gm);
    }
    if (!(scale_radius > 0.0) || !std::isfinite(scale_radius)) {
        return fail(ErrorCode::InvalidData, "scale_radius must be above 0 m, not {}", scale_radius);
    }
    if (!(cutoff >= 0.1 && cutoff <= 1000.0)) {
        return fail(ErrorCode::InvalidData, "cutoff must be 0.1 to 1000 scale radii, not {}",
                    cutoff);
    }
    return {};
}

std::vector<StateVector> plummer_sphere(const InitialCluster& cluster) {
    Pcg32 random(cluster.seed);
    // The share of an endless sphere's mass within the cutoff.
    const f64 c2 = cluster.cutoff * cluster.cutoff;
    const f64 within = std::pow(c2 / (1.0 + c2), 1.5);
    const f64 speed_scale = std::sqrt(cluster.gm / cluster.scale_radius);
    std::vector<StateVector> stars;
    stars.reserve(cluster.bodies);
    dvec3 centre(0.0);
    dvec3 drift(0.0);
    for (u32 i = 0; i < cluster.bodies; ++i) {
        // The radius that holds a random share of the mass.
        const f64 share = std::max(within * random.uniform(), 1e-12);
        const f64 r = 1.0 / std::sqrt(std::pow(share, -2.0 / 3.0) - 1.0);
        // The speed, as a part of the escape speed there: q^2 (1 - q^2)^(7/2), by rejection.
        f64 q = 0.0;
        f64 g = 0.0;
        do {
            q = random.uniform();
            g = random.uniform(0.0, 0.1); // the density is nowhere above 0.0925
        } while (g > q * q * std::pow(1.0 - q * q, 3.5));
        const f64 escape = std::sqrt(2.0) * std::pow(1.0 + r * r, -0.25);
        // One draw a statement: the order of a call's arguments is the compiler's choice.
        const dvec3 out = random.unit_vector();
        const dvec3 along = random.unit_vector();
        stars.push_back({.position = cluster.scale_radius * r * out,
                         .velocity = speed_scale * q * escape * along});
        centre += stars.back().position;
        drift += stars.back().velocity;
    }
    const f64 each = 1.0 / static_cast<f64>(cluster.bodies);
    for (StateVector& star : stars) {
        star.position -= each * centre;
        star.velocity -= each * drift;
    }
    return stars;
}

Result<> apply_initial_clusters(ecs::World& world, const ecs::ComponentTypes& components) {
    ecs::Registry& registry = world.registry();
    std::vector<ecs::Entity> patterns;
    for (const ecs::Entity entity : registry.view<InitialCluster>()) {
        if (!registry.all_of<ecs::Transform, GravityAffected>(entity)) {
            return fail(ErrorCode::InvalidData,
                        "{}: a plato.InitialCluster needs plato.Transform and "
                        "plato.GravityAffected, for its stars to have too",
                        describe(registry, entity));
        }
        if (ecs::child_count(registry, entity) > 0) {
            return fail(ErrorCode::InvalidData,
                        "{}: an entity with a plato.InitialCluster cannot have children",
                        describe(registry, entity));
        }
        patterns.push_back(entity);
    }
    std::ranges::sort(patterns); // the order they were made in: the same in every run
    for (const ecs::Entity pattern : patterns) {
        const InitialCluster cluster = registry.get<InitialCluster>(pattern);
        registry.remove<InitialCluster>(pattern);
        const ecs::Transform at = registry.get<ecs::Transform>(pattern);
        const dvec3 velocity = registry.get<GravityAffected>(pattern).velocity;
        const ecs::Entity parent = ecs::parent_of(registry, pattern);
        GravitySource source;
        if (const auto* given = registry.try_get<GravitySource>(pattern)) {
            source = *given; // its radius
        }
        source.gm = cluster.gm / static_cast<f64>(cluster.bodies);
        registry.emplace_or_replace<GravitySource>(pattern, source);

        const std::vector<StateVector> stars = plummer_sphere(cluster);
        for (usize i = 0; i < stars.size(); ++i) {
            const ecs::Entity star = i == 0 ? pattern : copy_entity(world, pattern, components);
            registry.get<GravityAffected>(star).velocity =
                velocity + at.rotation * stars[i].velocity;
            registry.get<ecs::Transform>(star).position =
                at.position + at.rotation * stars[i].position;
            if (star != pattern && parent != ecs::null_entity) {
                if (auto joined = ecs::set_parent(world, star, parent); !joined) {
                    return joined;
                }
            }
            ecs::settle(world, star);
        }
    }
    return {};
}

Result<> register_cluster_types(reflect::TypeRegistry& types) {
    if (auto added = types.add<InitialCluster>("plato.InitialCluster"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    return {};
}

} // namespace plato::sim
