// Commands: structural changes queued while systems iterate.
//
// Adding or removing components of a type a view is iterating, or destroying entities
// other than the current one, is unsafe in the middle of a loop over them. Systems queue
// such changes instead, each in its own queue, and the schedule applies the queues in
// system order when the system's stage ends (schedule.hpp):
//
//   for (auto [entity, life] : world.registry().view<Lifetime>().each()) {
//       if ((life.seconds -= context.dt) <= 0.0) {
//           context.commands().destroy(entity);
//       }
//   }
//
// Code outside systems uses world.commands(), applied after every stage too. Creating
// an entity (world.create()) is safe in a system that runs alone, but not while systems
// run in parallel: queue it, with push(), there.
//
// Commands run in the order they were queued. A command for an entity destroyed in the
// meantime does nothing. push() queues any function of the world, for changes the
// helpers do not cover (spawning a prefab, say).
#pragma once

#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/world.hpp>

#include <functional>
#include <utility>
#include <vector>

namespace plato::ecs {

class Commands {
public:
    using Command = std::move_only_function<void(World&)>;

    Commands() = default;
    Commands(const Commands&) = delete;
    Commands& operator=(const Commands&) = delete;
    Commands(Commands&&) noexcept = default;
    Commands& operator=(Commands&&) noexcept = default;
    ~Commands() = default;

    void push(Command command) { queue_.push_back(std::move(command)); }

    /// Destroys the entity and its descendants (World::destroy).
    void destroy(Entity entity);
    /// Adds the component, or replaces it.
    template <class T>
    void emplace(Entity entity, T component = {}) {
        push([entity, value = std::move(component)](World& world) mutable {
            if (world.alive(entity)) {
                world.registry().emplace_or_replace<T>(entity, std::move(value));
            }
        });
    }
    template <class T>
    void remove(Entity entity) {
        push([entity](World& world) {
            if (world.alive(entity)) {
                world.registry().remove<T>(entity);
            }
        });
    }
    /// set_parent(); a failure (a cycle) is logged.
    void set_parent(Entity child, Entity parent, Keep keep = Keep::Local);

    [[nodiscard]] usize size() const noexcept { return queue_.size(); }
    [[nodiscard]] bool empty() const noexcept { return queue_.empty(); }

    /// Runs the queued commands in order, then any they queued, until none are left.
    void apply(World& world);
    /// Drops every queued command.
    void clear() noexcept { queue_.clear(); }

private:
    std::vector<Command> queue_;
};

} // namespace plato::ecs
