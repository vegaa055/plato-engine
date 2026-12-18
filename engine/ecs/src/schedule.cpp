#include <plato/core/jobs.hpp>
#include <plato/core/profile.hpp>
#include <plato/core/time.hpp>
#include <plato/ecs/commands.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>

#include <algorithm>
#include <utility>

namespace plato::ecs {

bool Access::conflicts(const Access& other) const noexcept {
    if (!declared_ || !other.declared_) {
        return true;
    }
    for (const Item& mine : items_) {
        for (const Item& theirs : other.items_) {
            if (mine.type == theirs.type && (mine.write || theirs.write)) {
                return true;
            }
        }
    }
    return false;
}

void Access::prepare(Registry& registry) const {
    for (const Item& item : items_) {
        if (item.prepare != nullptr) {
            item.prepare(registry);
        }
    }
}

bool Schedule::add(Phase phase, std::string name, SystemFn function, Access access) {
    if (function == nullptr || find(name) != nullptr) {
        return false;
    }
    const auto index = static_cast<usize>(phase);
    SystemInfo system;
    system.name = std::move(name);
    system.phase = phase;
    system.function = function;
    system.access = std::move(access);
    phases_[index].push_back(std::move(system));
    stages_[index].valid = false;
    return true;
}

bool Schedule::remove(std::string_view name) {
    for (usize p = 0; p < phase_count; ++p) {
        auto& systems = phases_[p];
        const auto it = std::ranges::find(systems, name, &SystemInfo::name);
        if (it != systems.end()) {
            systems.erase(it);
            stages_[p].valid = false;
            return true;
        }
    }
    return false;
}

bool Schedule::set_enabled(std::string_view name, bool enabled) {
    for (usize p = 0; p < phase_count; ++p) {
        auto& systems = phases_[p];
        const auto it = std::ranges::find(systems, name, &SystemInfo::name);
        if (it != systems.end()) {
            if (it->enabled != enabled) {
                it->enabled = enabled;
                stages_[p].valid = false;
            }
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

u32 Schedule::stage_count(Phase phase) {
    const auto index = static_cast<usize>(phase);
    plan(index);
    return static_cast<u32>(stages_[index].starts.size() - 1); // starts ends with the end
}

/// Groups the enabled systems into stages: each system joins the current stage unless
/// it conflicts with a system already there (or either runs alone).
void Schedule::plan(usize phase) {
    PhaseStages& stages = stages_[phase];
    if (stages.valid) {
        return;
    }
    auto& systems = phases_[phase];
    stages.order.clear();
    stages.starts.assign(1, 0);
    for (usize i = 0; i < systems.size(); ++i) {
        SystemInfo& system = systems[i];
        if (!system.enabled) {
            continue;
        }
        const usize stage_start = stages.starts.back();
        bool conflict = false;
        for (usize k = stage_start; !conflict && k < stages.order.size(); ++k) {
            conflict = system.access.conflicts(systems[stages.order[k]].access);
        }
        if (conflict) {
            stages.starts.push_back(stages.order.size()); // a new stage
        }
        system.stage = static_cast<u32>(stages.starts.size() - 1);
        stages.order.push_back(i);
    }
    if (stages.order.size() > stages.starts.back()) {
        stages.starts.push_back(stages.order.size()); // closes the last stage
    }
    stages.valid = true;
}

void Schedule::run_one(SystemInfo& system, World& world, const SystemContext& context) const {
    SystemContext own = context;
    own.jobs = jobs_;
    own.command_queue = &system.state.commands;
    own.event_cursors = &system.state.cursors;
    Stopwatch timer;
    {
        PLATO_PROFILE_ZONE_DYNAMIC(system.name.c_str());
        system.function(world, own);
    }
    system.last_ms = timer.elapsed_seconds() * 1000.0;
    system.average_ms = system.runs == 0
                            ? system.last_ms
                            : system.average_ms + (system.last_ms - system.average_ms) / 30.0;
    ++system.runs;
}

void Schedule::run(Phase phase, World& world, const SystemContext& context) {
    if (phase == Phase::Input) {
        update_events(world, EventCadence::Frame);
    }
    const auto index = static_cast<usize>(phase);
    plan(index);
    // A system may not add, remove or toggle systems, so the plan holds for this run.
    const PhaseStages& stages = stages_[index];
    auto& systems = phases_[index];

    for (usize s = 0; s + 1 < stages.starts.size(); ++s) {
        const std::span<const usize> members(stages.order.data() + stages.starts[s],
                                             stages.starts[s + 1] - stages.starts[s]);
        if (members.size() == 1 || jobs_ == nullptr) {
            for (const usize i : members) {
                run_one(systems[i], world, context);
            }
        } else {
            PLATO_PROFILE_ZONE("Parallel stage");
            for (const usize i : members) {
                systems[i].access.prepare(world.registry());
            }
            world.set_parallel(true);
            // This thread runs a share too.
            jobs_->parallel_for(static_cast<u32>(members.size()), 1, [&](u32 begin, u32 end, u32) {
                for (u32 m = begin; m < end; ++m) {
                    run_one(systems[members[m]], world, context);
                }
            });
            world.set_parallel(false);
        }
        // After the stage, in system order, with or without threads: the same results.
        for (const usize i : members) {
            systems[i].state.commands.apply(world);
        }
        world.commands().apply(world);
    }

    if (phase == Phase::PostSim) {
        update_events(world, EventCadence::Tick);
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
    schedule.add(
        Phase::Sim, "Store previous transforms",
        [](World& world, const SystemContext&) { store_previous_transforms(world); },
        Access().read<WorldTransform>().write<PreviousWorldTransform>());
    schedule.add(
        Phase::PostSim, "Update world transforms",
        [](World& world, const SystemContext&) { update_world_transforms(world); },
        Access().read<Transform, Hierarchy, FrameOrigin>().write<WorldTransform>());
}

} // namespace plato::ecs
