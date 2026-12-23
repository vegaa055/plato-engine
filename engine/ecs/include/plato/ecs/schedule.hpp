// Systems and the order they run in.
//
// A system is a free function over the world. It has no state of its own: everything
// it reads or writes is a component or a world resource, so behaviour stays separate
// from data and every system can be swapped, disabled or tested alone.
//
//   void integrate_velocity(ecs::World& world, const ecs::SystemContext& context) {
//       for (auto [entity, transform, velocity] :
//            world.registry().view<ecs::Transform, Velocity>().each()) {
//           transform.position += velocity.linear * context.dt;
//       }
//   }
//   schedule.add(ecs::Phase::Sim, "Integrate velocity", integrate_velocity,
//                ecs::Access().read<Velocity>().write<ecs::Transform>());
//
// Each frame runs the phases in this order:
//
//   Input    once per frame    input becomes intent: controls, commands
//   Sim      once per tick     the fixed-step simulation (deterministic)
//   PostSim  once per tick     derived state: world transforms
//   Extract  once per frame    the latest state, interpolated, becomes render data
//   Render   once per frame    render data goes to the GPU
//
// Within a phase, systems run as if one after another, in the order they were added.
// A headless run uses only Input, Sim and PostSim. add_transform_systems() adds the
// engine's own systems; add it first, so "Store previous transforms" opens each tick.
//
// Parallel stages. A system that declares what it touches (Access) may run at the same
// time as its neighbours: consecutive systems that do not conflict (none writes what
// another reads or writes) form a stage, and with a job system (set_jobs) a stage's
// systems run at once; without one, one after another. A system declared with no
// Access has a stage to itself. Either way the results are the same, run after run:
//   - a system only waits for, and sees the writes of, the earlier systems it
//     conflicts with, and those come in earlier stages;
//   - structural changes go through context.commands(), one queue per system, applied
//     in system order when its stage ends, threads or not. A system therefore sees the
//     changes queued by systems in earlier stages, not by those in its own.
// Declarations are promises: a system that touches more than it declares races with
// its neighbours. World::create, World::destroy and world.commands() refuse to run
// during a parallel stage. Events (events.hpp) are resources: declare
// .send_events<T>() to send and .read_events<T>() to read.
//
// The schedule also updates the world's event queues: Frame queues before the Input
// phase, Tick queues after PostSim.
#pragma once

#include <plato/core/assert.hpp>
#include <plato/core/types.hpp>
#include <plato/ecs/commands.hpp>
#include <plato/ecs/events.hpp>
#include <plato/ecs/world.hpp>

#include <entt/core/type_info.hpp>

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace plato {
class JobSystem;
}

namespace plato::ecs {

enum class Phase : u8 { Input, Sim, PostSim, Extract, Render };
inline constexpr usize phase_count = 5;

[[nodiscard]] constexpr std::string_view to_string(Phase phase) noexcept {
    switch (phase) {
    case Phase::Input: return "Input";
    case Phase::Sim: return "Sim";
    case Phase::PostSim: return "PostSim";
    case Phase::Extract: return "Extract";
    case Phase::Render: return "Render";
    }
    return "?";
}

struct SystemContext {
    /// Sim and PostSim: this tick's length. Other phases: real seconds since the previous
    /// frame.
    f64 dt = 0.0;
    /// Sim and PostSim: the normal tick length. At high time warp `dt` is a whole multiple
    /// of it; a system whose error grows with its step splits `dt` into these. 0: `dt` is
    /// normal. Other phases: the normal tick length (0: not given).
    f64 normal_dt = 0.0;
    /// Simulated time: at the start of this tick (Sim, PostSim), or of the latest tick.
    f64 time = 0.0;
    /// Tick number (Sim, PostSim), or the number of ticks run so far.
    u64 tick = 0;
    /// Extract and Render: how far between the previous tick and the latest to show.
    f64 alpha = 1.0;

    // Set by the schedule for each system it runs.

    /// The job system, for a system that splits its own work (parallel_for); or null.
    JobSystem* jobs = nullptr;
    /// This system's queue of structural changes.
    Commands* command_queue = nullptr;
    /// This system's places in the event queues it reads.
    EventCursors* event_cursors = nullptr;

    [[nodiscard]] Commands& commands() const {
        PLATO_ASSERT(command_queue != nullptr, "no command queue: not run by a schedule");
        return *command_queue;
    }
};

using SystemFn = void (*)(World& world, const SystemContext& context);

/// The events of type T this system has not read yet (events.hpp).
template <class T>
[[nodiscard]] EventRange<T> read_events(World& world, const SystemContext& context) {
    PLATO_ASSERT(context.event_cursors != nullptr, "no event cursors: not run by a schedule");
    return events<T>(world).read(context.event_cursors->template get<T>());
}

/// What a system reads and writes: components (read, write), world resources
/// (read_resource, write_resource) and event queues (read_events, send_events). A
/// default Access declares nothing, and the system runs alone; Access::none() declares
/// that it touches nothing shared.
class Access {
public:
    [[nodiscard]] static Access none() {
        Access access;
        access.declared_ = true;
        return access;
    }

    template <class... T>
    Access& read() {
        (add<T>(false, true), ...);
        return *this;
    }
    template <class... T>
    Access& write() {
        (add<T>(true, true), ...);
        return *this;
    }
    template <class... T>
    Access& read_resource() {
        (add<T>(false, false), ...);
        return *this;
    }
    template <class... T>
    Access& write_resource() {
        (add<T>(true, false), ...);
        return *this;
    }
    template <class... T>
    Access& read_events() {
        return read_resource<Events<T>...>();
    }
    template <class... T>
    Access& send_events() {
        return write_resource<Events<T>...>();
    }

    /// False until something is declared: the system then runs alone.
    [[nodiscard]] bool declared() const noexcept { return declared_; }
    /// Whether the two may not run at once.
    [[nodiscard]] bool conflicts(const Access& other) const noexcept;
    /// Creates the storage of every declared component, so views made at once on other
    /// threads never create it.
    void prepare(Registry& registry) const;

private:
    struct Item {
        entt::id_type type = 0;
        bool write = false;
        void (*prepare)(Registry& registry) = nullptr; ///< components only
    };

    template <class T>
    void add(bool write, bool component) {
        declared_ = true;
        const entt::id_type type = entt::type_hash<T>::value();
        for (Item& item : items_) {
            if (item.type == type) {
                item.write = item.write || write;
                return;
            }
        }
        Item item{.type = type, .write = write};
        if (component) { // not `? :`, which GCC 14 rejects for a lambda and nullptr
            item.prepare = [](Registry& registry) { static_cast<void>(registry.storage<T>()); };
        }
        items_.push_back(item);
    }

    std::vector<Item> items_;
    bool declared_ = false;
};

/// What a system keeps between runs: its command queue and event places.
struct SystemState {
    Commands commands;
    EventCursors cursors;
};

struct SystemInfo {
    std::string name;
    Phase phase = Phase::Sim;
    SystemFn function = nullptr;
    Access access;
    bool enabled = true;
    u32 stage = 0;        ///< its stage in the phase (0-based); see the top of the file
    f64 last_ms = 0.0;    ///< Duration of the latest run.
    f64 average_ms = 0.0; ///< Exponential moving average, about the last 30 runs.
    u64 runs = 0;
    SystemState state;
};

class Schedule {
public:
    /// Adds a system to the end of its phase. Names are unique across the schedule.
    /// Returns false, adding nothing, if the name is taken or the function null.
    bool add(Phase phase, std::string name, SystemFn function, Access access = {});
    /// Removes a system by name; returns false if there is none.
    bool remove(std::string_view name);
    /// Enables or disables a system by name; returns false if there is none. A disabled
    /// system keeps its place.
    bool set_enabled(std::string_view name, bool enabled);
    [[nodiscard]] const SystemInfo* find(std::string_view name) const;

    /// Runs stages of declared systems in parallel on `jobs`; null runs everything on
    /// the calling thread. The job system must outlive the schedule's use of it.
    void set_jobs(JobSystem* jobs) noexcept { jobs_ = jobs; }
    [[nodiscard]] JobSystem* jobs() const noexcept { return jobs_; }

    /// Runs the phase's enabled systems, timing each.
    void run(Phase phase, World& world, const SystemContext& context);

    [[nodiscard]] std::span<const SystemInfo> systems(Phase phase) const noexcept {
        return phases_[static_cast<usize>(phase)];
    }
    /// Stages in the phase (each system's is SystemInfo::stage).
    [[nodiscard]] u32 stage_count(Phase phase);
    [[nodiscard]] usize size() const noexcept;

private:
    struct PhaseStages {
        /// System indices, each stage's in order; stage i is [starts[i], starts[i+1]).
        std::vector<usize> order;
        std::vector<usize> starts;
        bool valid = false;
    };

    void plan(usize phase);
    void run_one(SystemInfo& system, World& world, const SystemContext& context) const;

    std::array<std::vector<SystemInfo>, phase_count> phases_;
    std::array<PhaseStages, phase_count> stages_;
    JobSystem* jobs_ = nullptr;
};

/// "Store previous transforms" (Sim, first) and "Update world transforms" (PostSim).
void add_transform_systems(Schedule& schedule);

} // namespace plato::ecs
