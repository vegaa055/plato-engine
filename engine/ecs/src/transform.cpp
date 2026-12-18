#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>

#include <utility>
#include <vector>

namespace plato::ecs {

Transform compose(const Transform& parent, const Transform& local) noexcept {
    return {.position = parent.position + parent.rotation * (parent.scale * local.position),
            .rotation = glm::normalize(parent.rotation * local.rotation),
            .scale = parent.scale * local.scale};
}

Transform relative_to(const Transform& parent_world, const Transform& world) noexcept {
    const dquat inverse = glm::conjugate(parent_world.rotation); // unit quaternion
    return {.position = (inverse * (world.position - parent_world.position)) / parent_world.scale,
            .rotation = glm::normalize(inverse * world.rotation),
            .scale = world.scale / parent_world.scale};
}

dvec3 transform_point(const Transform& transform, const dvec3& point) noexcept {
    return transform.position + transform.rotation * (transform.scale * point);
}

Transform interpolate(const Transform& from, const Transform& to, f64 alpha) noexcept {
    return {.position = glm::mix(from.position, to.position, alpha),
            .rotation = glm::slerp(from.rotation, to.rotation, alpha),
            .scale = glm::mix(from.scale, to.scale, alpha)};
}

Transform interpolated_world_transform(const Registry& registry, Entity entity, f64 alpha) {
    const Transform& latest = registry.get<WorldTransform>(entity).value;
    const auto* previous = registry.try_get<PreviousWorldTransform>(entity);
    return previous != nullptr ? interpolate(previous->value, latest, alpha) : latest;
}

Entity frame_of(const Registry& registry, Entity entity) {
    for (Entity ancestor = parent_of(registry, entity); ancestor != null_entity;
         ancestor = parent_of(registry, ancestor)) {
        if (registry.all_of<FrameOrigin>(ancestor)) {
            return ancestor;
        }
    }
    return null_entity;
}

Transform compute_world_transform(const Registry& registry, Entity entity) {
    const auto* local = registry.try_get<Transform>(entity);
    const Transform own = local != nullptr ? *local : Transform{};
    const Entity parent = parent_of(registry, entity);
    if (parent == null_entity || registry.all_of<FrameOrigin>(parent)) {
        return own; // the frame's origin is the identity for what is in it
    }
    return compose(compute_world_transform(registry, parent), own);
}

void update_world_transforms(World& world) {
    Registry& registry = world.registry();

    // Entities outside any hierarchy: world = local.
    for (auto [entity, local, out] :
         registry.view<Transform, WorldTransform>(entt::exclude<Hierarchy>).each()) {
        out.value = local;
    }

    // Hierarchies: depth-first from each root, so a parent is always done before its
    // children.
    std::vector<std::pair<Entity, Transform>> pending; // entity, its parent's world
    for (auto [root, node] : registry.view<Hierarchy>().each()) {
        if (node.parent != null_entity) {
            continue;
        }
        const auto* root_local = registry.try_get<Transform>(root);
        const Transform root_world = root_local != nullptr ? *root_local : Transform{};
        if (auto* out = registry.try_get<WorldTransform>(root)) {
            out->value = root_world;
        }
        // A frame's origin is the identity for its descendants.
        const Transform root_inner = registry.all_of<FrameOrigin>(root) ? Transform{} : root_world;
        for (const Entity child : children(registry, root)) {
            pending.emplace_back(child, root_inner);
        }
        while (!pending.empty()) {
            const auto [entity, parent_world] = pending.back();
            pending.pop_back();
            const auto* local = registry.try_get<Transform>(entity);
            const Transform entity_world =
                local != nullptr ? compose(parent_world, *local) : parent_world;
            if (auto* out = registry.try_get<WorldTransform>(entity)) {
                out->value = entity_world;
            }
            const Transform inner =
                registry.all_of<FrameOrigin>(entity) ? Transform{} : entity_world;
            for (const Entity child : children(registry, entity)) {
                pending.emplace_back(child, inner);
            }
        }
    }
}

void store_previous_transforms(World& world) {
    for (auto [entity, latest, previous] :
         world.registry().view<WorldTransform, PreviousWorldTransform>().each()) {
        previous.value = latest.value;
    }
}

namespace {

void settle_from(Registry& registry, Entity entity, const Transform& world) {
    if (auto* latest = registry.try_get<WorldTransform>(entity)) {
        latest->value = world;
    }
    if (auto* previous = registry.try_get<PreviousWorldTransform>(entity)) {
        previous->value = world;
    }
    const auto* node = registry.try_get<Hierarchy>(entity);
    const Transform inner = registry.all_of<FrameOrigin>(entity) ? Transform{} : world;
    for (Entity child = node != nullptr ? node->first_child : null_entity; child != null_entity;
         child = registry.get<Hierarchy>(child).next_sibling) {
        const auto* local = registry.try_get<Transform>(child);
        settle_from(registry, child, local != nullptr ? compose(inner, *local) : inner);
    }
}

} // namespace

void settle(World& world, Entity root) {
    Registry& registry = world.registry();
    if (registry.valid(root)) {
        settle_from(registry, root, compute_world_transform(registry, root));
    }
}

void teleport(World& world, Entity entity, const Transform& local) {
    world.registry().emplace_or_replace<Transform>(entity, local);
    settle(world, entity); // children too: they would streak for a frame otherwise
}

} // namespace plato::ecs
