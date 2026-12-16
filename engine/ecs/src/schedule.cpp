#include <plato/core/profile.hpp>
#include <plato/core/time.hpp>
#include <plato/ecs/commands.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>

#include <algorithm>
#include <utility>

namespace plato::ecs {

bool Schedule::add(Phase phase, std::string name, SystemFn function) {
    if (function == nullptr || find(name) != nullptr) {
        return false;
    }
    phases_[static_cast<usize>(phase)].push_back(
        {.name = std::move(name), .phase = phase, .function = function});
    return true;
}

bool Schedule::remove(std::string_view name) {
    for (auto& systems : phases_) {
        const auto it = std::ranges::find(systems, name, &SystemInfo::name);
        if (it != systems.end()) {
            systems.erase(it);
            return true;
        }
    }
    return false;
}

bool Schedule::set_enabled(std::string_view name, bool enabled) {
    for (auto& systems : phases_) {
        const auto it = std::ranges::find(systems, name, &SystemInfo::name);
        if (it != systems.end()) {
            it->enabled = enabled;
            return true;
        }
    }
    return false;
}

const SystemInfo* Schedule::find(std::string_view name) const {
    for (const auto& systems : phases_) {
        const auto it = std::ranges::find(systems, name, &SystemInfo::name);
        if (it != systems.end()) {
            return &*it;
        }
    }
    return nullptr;
}

void Schedule::run(Phase phase, World& world, const SystemContext& context) {
    // By index: a system may not add or remove systems, but this stays safe if one does.
    auto& systems = phases_[static_cast<usize>(phase)];
    for (usize i = 0; i < systems.size(); ++i) {
        if (!systems[i].enabled) {
            continue;
        }
        Stopwatch timer;
        {
            PLATO_PROFILE_ZONE_DYNAMIC(systems[i].name.c_str());
            systems[i].function(world, context);
            world.commands().apply(world); // the system's queued changes, counted as its time
        }
        if (i >= systems.size()) {
            break;
        }
        SystemInfo& system = systems[i];
        system.last_ms = timer.elapsed_seconds() * 1000.0;
        system.average_ms = system.runs == 0
                                ? system.last_ms
                                : system.average_ms + (system.last_ms - system.average_ms) / 30.0;
        ++system.runs;
    }
}

usize Schedule::size() const noexcept {
    usize total = 0;
    for (const auto& systems : phases_) {
        total += systems.size();
    }
    return total;
}

void add_transform_systems(Schedule& schedule) {
    schedule.add(Phase::Sim, "Store previous transforms",
                 [](World& world, const SystemContext&) { store_previous_transforms(world); });
    schedule.add(Phase::PostSim, "Update world transforms",
                 [](World& world, const SystemContext&) { update_world_transforms(world); });
}

} // namespace plato::ecs
