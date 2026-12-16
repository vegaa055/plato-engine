#include <plato/core/assert.hpp>
#include <plato/core/log.hpp>
#include <plato/ecs/commands.hpp>

namespace plato::ecs {

void Commands::destroy(Entity entity) {
    push([entity](World& world) { world.destroy(entity); });
}

void Commands::set_parent(Entity child, Entity parent, Keep keep) {
    push([child, parent, keep](World& world) {
        if (!world.alive(child) || (parent != null_entity && !world.alive(parent))) {
            return;
        }
        if (auto attached = ecs::set_parent(world, child, parent, keep); !attached) {
            PLATO_LOG_ERROR("Queued set_parent failed: {}", attached.error());
        }
    });
}

void Commands::apply(World& world) {
    // Commands may queue more; a chain that never ends is a bug, not a workload.
    constexpr int max_rounds = 64;
    for (int round = 0; !queue_.empty(); ++round) {
        PLATO_ASSERT(round < max_rounds, "commands keep queueing commands");
        std::vector<Command> batch;
        batch.swap(queue_);
        for (Command& command : batch) {
            command(world);
        }
    }
}

} // namespace plato::ecs
