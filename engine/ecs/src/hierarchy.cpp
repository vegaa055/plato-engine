#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>

namespace plato::ecs {

namespace {

/// Takes the entity out of its parent's list of children; it keeps its own children.
void unlink(Registry& registry, Entity entity) {
    Hierarchy& node = registry.get<Hierarchy>(entity);
    if (node.parent == null_entity) {
        return;
    }
    Hierarchy& parent = registry.get<Hierarchy>(node.parent);
    if (node.previous_sibling != null_entity) {
        registry.get<Hierarchy>(node.previous_sibling).next_sibling = node.next_sibling;
    } else {
        parent.first_child = node.next_sibling;
    }
    if (node.next_sibling != null_entity) {
        registry.get<Hierarchy>(node.next_sibling).previous_sibling = node.previous_sibling;
    }
    --parent.children;
    node.parent = null_entity;
    node.previous_sibling = null_entity;
    node.next_sibling = null_entity;
}

} // namespace

Result<void> set_parent(World& world, Entity child, Entity parent, Keep keep) {
    Registry& registry = world.registry();
    if (!registry.valid(child)) {
        return fail(ErrorCode::InvalidArgument, "set_parent: the child is not alive");
    }
    if (parent != null_entity && !registry.valid(parent)) {
        return fail(ErrorCode::InvalidArgument, "set_parent: the parent is not alive");
    }
    if (parent == child || (parent != null_entity && is_descendant_of(registry, parent, child))) {
        return fail(ErrorCode::InvalidArgument,
                    "set_parent: an entity cannot be its own ancestor (cycle)");
    }
    if (parent_of(registry, child) == parent) {
        return {};
    }

    const bool keep_world = keep == Keep::World && registry.all_of<Transform>(child);
    const Transform world_before =
        keep_world ? compute_world_transform(registry, child) : Transform{};

    // Add components before taking references: insertion never moves existing ones.
    static_cast<void>(registry.get_or_emplace<Hierarchy>(child));
    if (parent != null_entity) {
        static_cast<void>(registry.get_or_emplace<Hierarchy>(parent));
    }
    unlink(registry, child);

    if (parent != null_entity) {
        Hierarchy& node = registry.get<Hierarchy>(child);
        Hierarchy& parent_node = registry.get<Hierarchy>(parent);
        node.parent = parent;
        if (parent_node.first_child == null_entity) {
            parent_node.first_child = child;
        } else {
            Entity last = parent_node.first_child;
            while (registry.get<Hierarchy>(last).next_sibling != null_entity) {
                last = registry.get<Hierarchy>(last).next_sibling;
            }
            registry.get<Hierarchy>(last).next_sibling = child;
            node.previous_sibling = last;
        }
        ++parent_node.children;
    }

    if (keep_world) {
        // Under a frame's origin, "world" is the frame itself. (Keep::World holds within
        // one frame: moving between frames is sim::Frames' job.)
        const Transform parent_world =
            parent != null_entity && !registry.all_of<FrameOrigin>(parent)
                ? compute_world_transform(registry, parent)
                : Transform{};
        registry.replace<Transform>(child, relative_to(parent_world, world_before));
    }
    return {};
}

void detach(World& world, Entity child, Keep keep) {
    if (world.alive(child)) {
        static_cast<void>(set_parent(world, child, null_entity, keep));
    }
}

Entity parent_of(const Registry& registry, Entity entity) {
    const auto* node = registry.valid(entity) ? registry.try_get<Hierarchy>(entity) : nullptr;
    return node != nullptr ? node->parent : Entity{null_entity};
}

u32 child_count(const Registry& registry, Entity entity) {
    const auto* node = registry.valid(entity) ? registry.try_get<Hierarchy>(entity) : nullptr;
    return node != nullptr ? node->children : 0;
}

bool is_descendant_of(const Registry& registry, Entity entity, Entity ancestor) {
    for (Entity at = parent_of(registry, entity); at != null_entity; at = parent_of(registry, at)) {
        if (at == ancestor) {
            return true;
        }
    }
    return false;
}

ChildRange children(const Registry& registry, Entity entity) {
    const auto* node = registry.valid(entity) ? registry.try_get<Hierarchy>(entity) : nullptr;
    return {registry, node != nullptr ? node->first_child : Entity{null_entity}};
}

} // namespace plato::ecs
