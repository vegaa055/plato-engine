// The world: every entity and component, stored by EnTT.
//
// Entities are plain ids. Components are plain structs of per-entity state; systems
// (schedule.hpp) are free functions that read and write them. Systems reach the
// registry directly, for views:
//
//   ecs::World world;
//   const ecs::Entity ship = world.create();
//   world.registry().emplace<ecs::Transform>(ship, ecs::Transform{.position = {0, -6, 0}});
//   for (auto [entity, transform, velocity] :
//        world.registry().view<ecs::Transform, Velocity>().each()) { ... }
//
// World-wide state that is not per entity (input, a frame's render list, event
// queues) lives in the registry's context, one value per type:
//
//   world.resources().emplace<RenderList>();
//   world.resources().get<RenderList>().instances.clear();
//
// Structural changes during iteration go through commands (commands.hpp): a system's
// own, context.commands(), or world.commands() for code outside systems.
//
// What World adds to the bare registry:
//   - destroy() removes an entity together with its children (hierarchy.hpp);
//   - removing an entity from a hierarchy in any way (destroying it through the
//     registry, removing its Hierarchy) keeps its parent's and children's links valid;
//   - every Transform gets a WorldTransform and a PreviousWorldTransform
//     (transform.hpp), so systems never add them mid-iteration.
#pragma once

#include <plato/core/types.hpp>

#include <entt/entity/registry.hpp>

namespace plato::ecs {

class Commands;

using Entity = entt::entity;
using Registry = entt::registry;
inline constexpr entt::null_t null_entity = entt::null;

class World {
public:
    World();
    ~World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    // The registry's signal handlers do not refer to the World, so moving is safe.
    World(World&&) noexcept = default;
    World& operator=(World&&) noexcept = default;

    /// Not during a parallel stage (schedule.hpp): queue it with commands instead.
    [[nodiscard]] Entity create() {
        check_not_parallel("World::create");
        return registry_.create();
    }
    /// Destroys the entity and all its descendants, children before parents. Does nothing
    /// for an entity that is not alive. Not during a parallel stage.
    void destroy(Entity entity);
    /// Destroys every entity; resources stay.
    void clear();

    [[nodiscard]] bool alive(Entity entity) const { return registry_.valid(entity); }
    /// Entities alive.
    [[nodiscard]] usize size() const;

    [[nodiscard]] Registry& registry() noexcept { return registry_; }
    [[nodiscard]] const Registry& registry() const noexcept { return registry_; }

    /// Changes queued for after the running system (commands.hpp): for code outside
    /// systems. Systems use context.commands(). Not during a parallel stage.
    [[nodiscard]] Commands& commands();

    /// Set by the schedule while systems run on several threads.
    void set_parallel(bool parallel) noexcept { parallel_ = parallel; }
    [[nodiscard]] bool parallel() const noexcept { return parallel_; }

    /// World-wide state, one value per type (the registry's context).
    [[nodiscard]] auto& resources() noexcept { return registry_.ctx(); }
    [[nodiscard]] const auto& resources() const noexcept { return registry_.ctx(); }

private:
    void connect_signals();
    void check_not_parallel(const char* what) const;

    Registry registry_;
    bool parallel_ = false;
};

} // namespace plato::ecs
