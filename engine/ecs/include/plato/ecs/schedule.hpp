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
//   schedule.add(ecs::Phase::Sim, "Integrate velocity", integrate_velocity);
//
// Each frame runs the phases in this order:
//
//   Input    once per frame    input becomes intent: controls, commands
//   Sim      once per tick     the fixed-step simulation (deterministic)
//   PostSim  once per tick     derived state: world transforms
//   Extract  once per frame    the latest state, interpolated, becomes render data
//   Render   once per frame    render data goes to the GPU
//
// Within a phase, systems run in the order they were added. After each system, the
// commands it queued (world.commands()) are applied, so the next system sees them. A headless run
// uses only Input, Sim and PostSim. add_transform_systems() adds the engine's own systems; add it
// first, so "Store previous transforms" opens each tick.
#pragma once

#include <plato/core/types.hpp>
#include <plato/ecs/world.hpp>

#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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
    /// Sim and PostSim: the fixed tick length. Other phases: real seconds since the
    /// previous frame.
    f64 dt = 0.0;
    /// Simulated time: at the start of this tick (Sim, PostSim), or of the latest tick.
    f64 time = 0.0;
    /// Tick number (Sim, PostSim), or the number of ticks run so far.
    u64 tick = 0;
    /// Extract and Render: how far between the previous tick and the latest to show.
    f64 alpha = 1.0;
};

using SystemFn = void (*)(World& world, const SystemContext& context);

struct SystemInfo {
    std::string name;
    Phase phase = Phase::Sim;
    SystemFn function = nullptr;
    bool enabled = true;
    f64 last_ms = 0.0;    ///< Duration of the latest run.
    f64 average_ms = 0.0; ///< Exponential moving average, about the last 30 runs.
    u64 runs = 0;
};

class Schedule {
public:
    /// Adds a system to the end of its phase. Names are unique across the schedule.
    /// Returns false, adding nothing, if the name is taken or the function null.
    bool add(Phase phase, std::string name, SystemFn function);
    /// Removes a system by name; returns false if there is none.
    bool remove(std::string_view name);
    /// Enables or disables a system by name; returns false if there is none. A disabled
    /// system keeps its place.
    bool set_enabled(std::string_view name, bool enabled);
    [[nodiscard]] const SystemInfo* find(std::string_view name) const;

    /// Runs the phase's enabled systems in order, timing each.
    void run(Phase phase, World& world, const SystemContext& context);

    [[nodiscard]] std::span<const SystemInfo> systems(Phase phase) const noexcept {
        return phases_[static_cast<usize>(phase)];
    }
    [[nodiscard]] usize size() const noexcept;

private:
    std::array<std::vector<SystemInfo>, phase_count> phases_;
};

/// "Store previous transforms" (Sim, first) and "Update world transforms" (PostSim).
void add_transform_systems(Schedule& schedule);

} // namespace plato::ecs
