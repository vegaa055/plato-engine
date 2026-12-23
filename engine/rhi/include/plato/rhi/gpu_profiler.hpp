// GpuProfiler: how long the GPU spends on each part of a frame, from timestamp queries.
//
//   profiler.begin_frame(cmd, slot);
//   {
//       const GpuScope scope(device, &profiler, cmd, "Meshes");  // label + timing
//       ...record draws...
//   }
//   profiler.end_frame(cmd);
//   ...submit; frames later, once the GPU has finished that slot:
//   profiler.collect(slot);   // then frame_ms() and zones()
//
// One block of queries per frame slot, so results are read only after the frame that
// wrote them has finished (the caller's timeline wait), and reading never stalls. A GPU
// whose graphics queue has no timestamps gets a profiler that times nothing; labels
// still work.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/vulkan.hpp>

#include <span>
#include <string_view>
#include <vector>

namespace plato::rhi {

class Device;

struct GpuTiming {
    std::string_view name; ///< As passed to begin_zone (must outlive the profiler).
    f64 milliseconds = 0.0;
};

class GpuProfiler {
public:
    /// `frame_slots`: frames in flight. `max_zones`: zones per frame; more are not timed.
    [[nodiscard]] static Result<GpuProfiler> create(const Device& device, u32 frame_slots,
                                                    u32 max_zones = 16);

    GpuProfiler() = default;
    ~GpuProfiler();
    GpuProfiler(GpuProfiler&& other) noexcept;
    GpuProfiler& operator=(GpuProfiler&& other) noexcept;
    GpuProfiler(const GpuProfiler&) = delete;
    GpuProfiler& operator=(const GpuProfiler&) = delete;

    /// False when the GPU cannot time its graphics queue: every call is then a no-op.
    [[nodiscard]] bool enabled() const noexcept { return pool_ != VK_NULL_HANDLE; }

    /// Start timing a frame in `slot`, at the start of its command buffer (outside any
    /// render pass). The slot's previous results are discarded if not collected.
    void begin_frame(VkCommandBuffer cmd, u32 slot);
    /// Returns a zone id for end_zone (an invalid id when out of zones: ignored).
    [[nodiscard]] u32 begin_zone(VkCommandBuffer cmd, std::string_view name);
    void end_zone(VkCommandBuffer cmd, u32 zone);
    void end_frame(VkCommandBuffer cmd);

    /// Read `slot`'s last recorded frame. Call only once the GPU has finished it.
    /// Returns false if the slot holds no finished frame (never used, or skipped).
    bool collect(u32 slot);

    /// The last collected frame: total GPU time, and each zone's in recording order. Zones of
    /// one name are one, at the first's place, with their time together.
    [[nodiscard]] f64 frame_ms() const noexcept { return frame_ms_; }
    [[nodiscard]] std::span<const GpuTiming> zones() const noexcept { return results_; }

private:
    struct Zone {
        std::string_view name;
        bool ended = false;
    };
    struct Slot {
        std::vector<Zone> zones;
        bool recorded = false; ///< begin_frame and end_frame both recorded.
    };

    [[nodiscard]] u32 query(u32 slot, u32 index) const noexcept {
        return slot * queries_per_slot_ + index;
    }
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkQueryPool pool_ = VK_NULL_HANDLE;
    u32 slot_count_ = 0;
    u32 max_zones_ = 0;
    u32 queries_per_slot_ = 0; ///< 2 for the frame, then 2 per zone.
    f64 ns_per_tick_ = 1.0;
    u64 tick_mask_ = ~u64{0};
    u32 current_ = 0; ///< Slot being recorded.
    std::vector<Slot> slots_;
    std::vector<u64> raw_;
    std::vector<GpuTiming> results_;
    f64 frame_ms_ = 0.0;
};

/// A labelled, timed region of a command buffer, for one scope. Either part is
/// skipped when unavailable (no debug utils, null or disabled profiler).
class GpuScope {
public:
    GpuScope(const Device& device, GpuProfiler* profiler, VkCommandBuffer cmd,
             std::string_view name);
    ~GpuScope();
    GpuScope(const GpuScope&) = delete;
    GpuScope& operator=(const GpuScope&) = delete;
    GpuScope(GpuScope&&) = delete;
    GpuScope& operator=(GpuScope&&) = delete;

private:
    const Device* device_;
    GpuProfiler* profiler_;
    VkCommandBuffer cmd_;
    u32 zone_ = ~0U;
};

} // namespace plato::rhi
