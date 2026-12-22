#include <plato/core/assert.hpp>
#include <plato/ecs/commands.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world.hpp>

#include <vector>

namespace plato::ecs {

namespace {

// Signal handlers. They see the component before it is removed, and may run while the
// registry is being cleared (other entities' components may already be gone), so they
// only ever look others up with try_get.

void on_transform_added(Registry& registry, Entity entity) {
    const Transform world = compute_world_transform(registry, entity);
    registry.emplace_or_replace<WorldTransform>(entity, WorldTransform{.value = world});
    registry.emplace_or_replace<PreviousWorldTransform>(entity,
                                                        PreviousWorldTransform{.value = world});
}

void on_transform_removed(Registry& registry, Entity entity) {
    registry.remove<WorldTransform, PreviousWorldTransform>(entity);
}

/// Unlinks the entity from its parent's children and makes its own children roots.
void on_hierarchy_removed(Registry& registry, Entity entity) {
    const Hierarchy& node = registry.get<Hierarchy>(entity);
    if (auto* previous = registry.try_get<Hierarchy>(node.previous_sibling)) {
        previous->next_sibling = node.next_sibling;
    } else if (auto* parent = registry.try_get<Hierarchy>(node.parent)) {
        parent->first_child = node.next_sibling;
    }
    if (auto* next = registry.try_get<Hierarchy>(node.next_sibling)) {
        next->previous_sibling = node.previous_sibling;
    }
    if (auto* parent = registry.try_get<Hierarchy>(node.parent); parent != nullptr) {
        --parent->children;
        if (parent->last_child == entity) {
            parent->last_child = node.previous_sibling;
        }
    }

    Entity child = node.first_child;
    while (auto* link = registry.try_get<Hierarchy>(child)) {
        const Entity next = link->next_sibling;
        link->parent = null_entity;
        link->previous_sibling = null_entity;
        link->next_sibling = null_entity;
        child = next;
    }
}

} // namespace

World::World() {
    connect_signals();
    registry_.ctx().emplace<Commands>();
}

Commands& World::commands() {
    check_not_parallel("World::commands");
    return registry_.ctx().get<Commands>();
}

void World::check_not_parallel([[maybe_unused]] const char* what) const {
    PLATO_ASSERT(!parallel_, "{} during a parallel stage: queue it with context.commands()", what);
}

World::~World() = default;

void World::connect_signals() {
    registry_.on_construct<Transform>().connect<&on_transform_added>();
    registry_.on_destroy<Transform>().connect<&on_transform_removed>();
    registry_.on_destroy<Hierarchy>().connect<&on_hierarchy_removed>();
}

void World::destroy(Entity entity) {
    check_not_parallel("World::destroy");
    if (!registry_.valid(entity)) {
        return;
    }
    // Post-order: children before their parents, so each removal unlinks a leaf.
    std::vector<Entity> pending{entity};
    std::vector<Entity> order;
    while (!pending.empty()) {
        const Entity next = pending.back();
        pending.pop_back();
        order.push_back(next);
        for (const Entity child : children(registry_, next)) {
            pending.push_back(child);
        }
    }
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        registry_.destroy(*it);
    }
}

void World::clear() {
    registry_.clear();
}

usize World::size() const {
    const auto* entities = registry_.storage<Entity>();
    return entities != nullptr ? entities->free_list() : 0;
}

} // namespace plato::ecs
