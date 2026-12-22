// Parent-child links between entities.
//
// An entity in a hierarchy has a Hierarchy component: its parent and its place in the
// parent's list of children (an intrusive, doubly linked list kept in the components
// themselves, so it holds no pointers and no heap memory). Entities without one are
// roots. Change it only through the functions here, which keep every link consistent;
// systems read it.
//
//   ecs::set_parent(world, moon, planet);                // keep the moon's local transform
//   ecs::set_parent(world, cargo, ship, ecs::Keep::World); // stay put in the world
//   for (const ecs::Entity child : ecs::children(world.registry(), ship)) { ... }
//   world.destroy(ship);                                  // the cargo goes too
//
// Children are kept in the order they were attached. Detaching an entity makes it a
// root; destroying a parent through World::destroy() destroys its descendants, while
// destroying it through the registry (or removing its Hierarchy) detaches them.
#pragma once

#include <plato/core/result.hpp>
#include <plato/ecs/world.hpp>

#include <iterator>

namespace plato::ecs {

struct Hierarchy {
    Entity parent = null_entity;
    Entity first_child = null_entity;
    Entity last_child = null_entity;
    Entity next_sibling = null_entity;
    Entity previous_sibling = null_entity;
    u32 children = 0;
};

/// What a re-parented entity keeps: its local transform (it moves with the new parent's
/// frame) or its world transform (its local transform is recomputed).
enum class Keep : u8 { Local, World };

/// Attaches `child` as the last child of `parent`, detaching it from any previous
/// parent first. A null `parent` makes it a root. Fails, changing nothing, if either is
/// not alive or if `parent` is `child` or one of its descendants.
Result<void> set_parent(World& world, Entity child, Entity parent, Keep keep = Keep::Local);
/// Makes `child` a root. Same as set_parent(world, child, null_entity, keep).
void detach(World& world, Entity child, Keep keep = Keep::Local);

/// The parent, or null for a root (or an entity that is not alive).
[[nodiscard]] Entity parent_of(const Registry& registry, Entity entity);
[[nodiscard]] u32 child_count(const Registry& registry, Entity entity);
/// True if `ancestor` is the parent of `entity`, or its parent's parent, and so on.
[[nodiscard]] bool is_descendant_of(const Registry& registry, Entity entity, Entity ancestor);

/// The direct children of an entity, in order, for range-for. Do not re-parent or
/// destroy the children while iterating.
class ChildRange {
public:
    class Iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = Entity;
        using difference_type = std::ptrdiff_t;
        using pointer = const Entity*;
        using reference = Entity;

        Iterator() = default;
        Iterator(const Registry* registry, Entity entity)
            : registry_(registry)
            , entity_(entity) {}

        [[nodiscard]] Entity operator*() const noexcept { return entity_; }
        Iterator& operator++() {
            entity_ = registry_->get<Hierarchy>(entity_).next_sibling;
            return *this;
        }
        Iterator operator++(int) {
            Iterator previous = *this;
            ++*this;
            return previous;
        }
        friend bool operator==(const Iterator& a, const Iterator& b) noexcept {
            return a.entity_ == b.entity_;
        }

    private:
        const Registry* registry_ = nullptr;
        Entity entity_ = null_entity;
    };

    ChildRange(const Registry& registry, Entity first)
        : registry_(&registry)
        , first_(first) {}

    [[nodiscard]] Iterator begin() const { return {registry_, first_}; }
    [[nodiscard]] Iterator end() const { return {registry_, null_entity}; }

private:
    const Registry* registry_;
    Entity first_;
};

[[nodiscard]] ChildRange children(const Registry& registry, Entity entity);

} // namespace plato::ecs
