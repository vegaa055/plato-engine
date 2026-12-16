// Stats panel building blocks: a rolling history for graphs, and ImGui sections for
// frame times, GPU passes, the renderer and GPU memory. An app composes them into its
// own window, next to sections of its own:
//
//   ImGui::Begin("Stats");
//   ui::frame_time_section(frame_history, gpu_history, loop_stats.frames_per_second);
//   ui::gpu_timings_section(renderer.stats());
//   ui::gpu_memory_section(renderer.device().memory_heaps());
//   ImGui::End();
#pragma once

#include <plato/core/types.hpp>

#include <span>
#include <string>
#include <vector>

namespace plato {
namespace render {
struct RendererStats;
}
namespace ecs {
class World;
class Schedule;
} // namespace ecs
namespace rhi {
struct MemoryHeapStats;
}
} // namespace plato

namespace plato::ui {

/// The last `capacity` values of something measured once per frame (milliseconds),
/// oldest first once full.
class FrameHistory {
public:
    explicit FrameHistory(usize capacity = 240);

    void push(f32 value);
    void clear() noexcept;

    [[nodiscard]] usize size() const noexcept { return count_; }
    [[nodiscard]] usize capacity() const noexcept { return values_.size(); }
    [[nodiscard]] bool empty() const noexcept { return count_ == 0; }

    /// The newest value (0 when empty).
    [[nodiscard]] f32 latest() const noexcept;
    [[nodiscard]] f32 average() const noexcept;
    [[nodiscard]] f32 minimum() const noexcept;
    [[nodiscard]] f32 maximum() const noexcept;
    /// The value `fraction` (0-1) of the way up the sorted values: 0.99 is the 99th
    /// percentile, the frame time that only 1% of frames exceed.
    [[nodiscard]] f32 percentile(f32 fraction) const;

    /// For ImGui::PlotLines: the storage and the index of the oldest value.
    [[nodiscard]] const f32* data() const noexcept { return values_.data(); }
    [[nodiscard]] usize offset() const noexcept { return count_ < values_.size() ? 0 : next_; }

private:
    std::vector<f32> values_;
    usize next_ = 0;
    usize count_ = 0;
};

/// "512 B", "1.50 KiB", "3.20 MiB", "11.0 GiB".
[[nodiscard]] std::string format_bytes(u64 bytes);

/// FPS, frame times (latest, average, 99th percentile) and their graphs. `frame_ms`:
/// time between frames (including any vsync wait); `gpu_ms`: GPU time per frame.
void frame_time_section(const FrameHistory& frame_ms, const FrameHistory& gpu_ms,
                        f64 frames_per_second);
/// GPU time per pass, as a table with bars.
void gpu_timings_section(const render::RendererStats& stats);
/// Resolution, frames in flight, draws, triangles, meshes, uploads, rebuilds, deletion
/// queue and shader reloads.
void renderer_section(const render::RendererStats& stats);
/// One bar per memory heap: this process's usage against its budget.
void gpu_memory_section(std::span<const rhi::MemoryHeapStats> heaps);
/// Entities, then each phase's systems with their average time. The checkboxes turn
/// systems on and off.
void world_section(const ecs::World& world, ecs::Schedule& schedule);

} // namespace plato::ui
