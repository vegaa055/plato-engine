#include <plato/ecs/events.hpp>

namespace plato::ecs {

void update_events(World& world, EventCadence cadence) {
    const auto* queues = world.resources().find<EventQueues>();
    if (queues == nullptr) {
        return;
    }
    for (const EventQueues::Queue& queue : queues->queues) {
        if (queue.cadence == cadence) {
            queue.update(world);
        }
    }
}

void clear_events(World& world) {
    const auto* queues = world.resources().find<EventQueues>();
    if (queues == nullptr) {
        return;
    }
    for (const EventQueues::Queue& queue : queues->queues) {
        queue.clear(world);
    }
}

} // namespace plato::ecs
