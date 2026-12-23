#include <plato/ecs/schedule.hpp>
#include <plato/ecs/world.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/device.hpp>
#include <plato/ui/stats.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <numeric>
#include <tuple>

#include <imgui.h>

namespace plato::ui {
namespace {

/// Values for the plot, oldest first, whether or not the ring has wrapped.
void plot(const char* label, const FrameHistory& history, f32 scale_max, ImVec2 size) {
    ImGui::PlotLines(label, history.data(), static_cast<int>(history.size()),
                     static_cast<int>(history.offset()), nullptr, 0.0F, scale_max, size);
}

/// A round upper bound for a graph, so its scale does not jitter every frame.
f32 graph_ceiling(f32 value) {
    for (const f32 step : {0.5F, 1.0F, 2.0F, 4.0F, 8.0F, 17.0F, 34.0F, 50.0F, 100.0F, 250.0F}) {
        if (value <= step) {
            return step;
        }
    }
    return std::ceil(value / 250.0F) * 250.0F;
}

void row(const char* name, const std::string& value) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::TextUnformatted(name);
    ImGui::TableSetColumnIndex(1);
    ImGui::TextUnformatted(value.c_str());
}

} // namespace

FrameHistory::FrameHistory(usize capacity)
    : values_(std::max<usize>(capacity, 1), 0.0F) {}

void FrameHistory::push(f32 value) {
    values_[next_] = value;
    next_ = (next_ + 1) % values_.size();
    count_ = std::min(count_ + 1, values_.size());
}

void FrameHistory::clear() noexcept {
    next_ = 0;
    count_ = 0;
}

f32 FrameHistory::latest() const noexcept {
    if (count_ == 0) {
        return 0.0F;
    }
    return values_[(next_ + values_.size() - 1) % values_.size()];
}

f32 FrameHistory::average() const noexcept {
    if (count_ == 0) {
        return 0.0F;
    }
    // When not yet full, the values are the first count_ slots.
    const f64 sum =
        std::accumulate(values_.begin(), values_.begin() + static_cast<long long>(count_), 0.0,
                        [](f64 total, f32 v) { return total + static_cast<f64>(v); });
    return static_cast<f32>(sum / static_cast<f64>(count_));
}

f32 FrameHistory::minimum() const noexcept {
    if (count_ == 0) {
        return 0.0F;
    }
    return *std::min_element(values_.begin(), values_.begin() + static_cast<long long>(count_));
}

f32 FrameHistory::maximum() const noexcept {
    if (count_ == 0) {
        return 0.0F;
    }
    return *std::max_element(values_.begin(), values_.begin() + static_cast<long long>(count_));
}

f32 FrameHistory::percentile(f32 fraction) const {
    if (count_ == 0) {
        return 0.0F;
    }
    std::vector<f32> sorted(values_.begin(), values_.begin() + static_cast<long long>(count_));
    std::ranges::sort(sorted);
    const f32 clamped = std::clamp(fraction, 0.0F, 1.0F);
    const auto index =
        static_cast<usize>(std::lround(static_cast<f64>(clamped) * static_cast<f64>(count_ - 1)));
    return sorted[index];
}

std::string format_bytes(u64 bytes) {
    constexpr const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
    if (bytes < 1024) {
        return std::format("{} B", bytes);
    }
    auto value = static_cast<f64>(bytes);
    usize unit = 0;
    while (value >= 1024.0 && unit + 1 < std::size(units)) {
        value /= 1024.0;
        ++unit;
    }
    // Three significant digits.
    if (value >= 100.0) {
        return std::format("{:.0f} {}", value, units[unit]);
    }
    if (value >= 10.0) {
        return std::format("{:.1f} {}", value, units[unit]);
    }
    return std::format("{:.2f} {}", value, units[unit]);
}

void frame_time_section(const FrameHistory& frame_ms, const FrameHistory& gpu_ms,
                        f64 frames_per_second) {
    if (!ImGui::CollapsingHeader("Frame time", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    ImGui::Text("%.0f fps", frames_per_second);
    if (ImGui::BeginTable("frame_times", 4, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("ms");
        ImGui::TableSetupColumn("latest");
        ImGui::TableSetupColumn("average");
        ImGui::TableSetupColumn("99%");
        ImGui::TableHeadersRow();
        for (const auto& [name, history] :
             {std::pair{"frame", &frame_ms}, std::pair{"GPU", &gpu_ms}}) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(name);
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%6.2f", static_cast<f64>(history->latest()));
            ImGui::TableSetColumnIndex(2);
            ImGui::Text("%6.2f", static_cast<f64>(history->average()));
            ImGui::TableSetColumnIndex(3);
            ImGui::Text("%6.2f", static_cast<f64>(history->percentile(0.99F)));
        }
        ImGui::EndTable();
    }
    // Each graph has its own scale: a 0.5 ms GPU frame would be a flat line on a 16 ms one.
    const ImVec2 size(-1.0F, 48.0F * ImGui::GetStyle().FontScaleDpi);
    for (const auto& [id, name, history] :
         {std::tuple{"##frame", "frame", &frame_ms}, std::tuple{"##gpu", "GPU", &gpu_ms}}) {
        const f32 ceiling = graph_ceiling(history->maximum());
        const ImVec2 corner = ImGui::GetCursorScreenPos();
        plot(id, *history, ceiling, size);
        ImGui::GetWindowDrawList()->AddText(
            ImVec2(corner.x + 4.0F, corner.y + 2.0F), ImGui::GetColorU32(ImGuiCol_TextDisabled),
            std::format("{}, 0-{:g} ms", name, static_cast<f64>(ceiling)).c_str());
    }
}

void gpu_timings_section(const render::RendererStats& stats) {
    const bool open = ImGui::CollapsingHeader("GPU passes", ImGuiTreeNodeFlags_DefaultOpen);
    ImGui::SetItemTooltip("Each pass runs from the end of the work before it to the end of\n"
                          "its own. Passes overlap on the GPU, so a pass shows only the\n"
                          "time it adds after the previous one finishes.");
    if (!open) {
        return;
    }
    if (stats.gpu_zones.empty()) {
        ImGui::TextDisabled("No GPU timings (this GPU cannot time its graphics queue)");
        return;
    }
    if (ImGui::BeginTable("gpu_passes", 3, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("pass");
        ImGui::TableSetupColumn("ms");
        ImGui::TableSetupColumn("share", ImGuiTableColumnFlags_WidthStretch);
        for (const rhi::GpuTiming& zone : stats.gpu_zones) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextUnformatted(zone.name.data(), zone.name.data() + zone.name.size());
            ImGui::TableSetColumnIndex(1);
            ImGui::Text("%.3f", zone.milliseconds);
            ImGui::TableSetColumnIndex(2);
            const f64 share =
                stats.gpu_frame_ms > 0.0 ? zone.milliseconds / stats.gpu_frame_ms : 0.0;
            ImGui::ProgressBar(static_cast<f32>(share), ImVec2(-1.0F, 0.0F), "");
        }
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextUnformatted("whole frame");
        ImGui::TableSetColumnIndex(1);
        ImGui::Text("%.3f", stats.gpu_frame_ms);
        ImGui::EndTable();
    }
}

void renderer_section(const render::RendererStats& stats) {
    if (!ImGui::CollapsingHeader("Renderer")) {
        return;
    }
    if (ImGui::BeginTable("renderer", 2, ImGuiTableFlags_SizingFixedFit)) {
        row("resolution", std::format("{} x {}", stats.width, stats.height));
        row("frames in flight", std::format("{}", stats.frames_in_flight));
        row("CPU waited on GPU", std::format("{:.2f} ms", stats.gpu_wait_ms));
        row("meshes drawn", std::format("{} instances, {} meshlets, {} commands", stats.instances,
                                        stats.meshlets, stats.draw_commands));
        row("meshlets drawn", std::format("{} ({} triangles)", stats.draws, stats.triangles));
        row("left out", std::format("{} outside, {} facing away, {} hidden", stats.outside,
                                    stats.facing_away, stats.hidden));
        row("debug lines", std::format("{}", stats.debug_lines));
        row("meshes",
            std::format("{} in {} of {}", stats.meshes, format_bytes(stats.mesh_bytes_used),
                        format_bytes(stats.mesh_bytes)));
        row("materials", std::format("{} ({} pipelines, {} bound)", stats.materials,
                                     stats.material_pipelines, stats.pipeline_binds));
        row("passes", std::format("{} ({} dropped), {} barriers", stats.passes,
                                  stats.dropped_passes, stats.barriers));
        row("passes' images",
            std::format("{} in {}", stats.transient_images, format_bytes(stats.transient_bytes)));
        row("exposure", std::format("{:+.2f} stops", stats.exposure_stops));
        row("uploaded", format_bytes(stats.uploaded_bytes));
        row("presented / skipped",
            std::format("{} / {}", stats.frames_presented, stats.frames_skipped));
        row("swapchain rebuilds", std::format("{}", stats.swapchain_rebuilds));
        row("pending deletions", std::format("{}", stats.pending_deletions));
        row("shader reloads",
            std::format("{} ok, {} rejected", stats.shader_reloads, stats.failed_shader_reloads));
        ImGui::EndTable();
    }
}

void gpu_memory_section(std::span<const rhi::MemoryHeapStats> heaps) {
    if (!ImGui::CollapsingHeader("GPU memory")) {
        return;
    }
    for (usize i = 0; i < heaps.size(); ++i) {
        const rhi::MemoryHeapStats& heap = heaps[i];
        ImGui::Text("Heap %zu (%s, %s)", i, heap.device_local ? "VRAM" : "system",
                    format_bytes(heap.size).c_str());
        const f64 fraction =
            heap.budget > 0 ? static_cast<f64>(heap.usage) / static_cast<f64>(heap.budget) : 0.0;
        const std::string overlay =
            std::format("{} of {} budget", format_bytes(heap.usage), format_bytes(heap.budget));
        ImGui::ProgressBar(static_cast<f32>(fraction), ImVec2(-1.0F, 0.0F), overlay.c_str());
        ImGui::TextDisabled("  Plato: %s in %u allocations (%s reserved)",
                            format_bytes(heap.used_bytes).c_str(), heap.allocations,
                            format_bytes(heap.allocated_bytes).c_str());
    }
}

void world_section(const ecs::World& world, ecs::Schedule& schedule) {
    if (!ImGui::CollapsingHeader("World", ImGuiTreeNodeFlags_DefaultOpen)) {
        return;
    }
    ImGui::Text("%zu entities, %zu systems (%s)", world.size(), schedule.size(),
                schedule.jobs() != nullptr ? "stages run in parallel" : "one at a time");
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
    if (!ImGui::BeginTable("systems", 3, flags)) {
        return;
    }
    ImGui::TableSetupColumn("system", ImGuiTableColumnFlags_WidthStretch);
    ImGui::TableSetupColumn("stage", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn("ms", ImGuiTableColumnFlags_WidthFixed);
    for (usize p = 0; p < ecs::phase_count; ++p) {
        const auto phase = static_cast<ecs::Phase>(p);
        if (schedule.systems(phase).empty()) {
            continue;
        }
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", std::string(ecs::to_string(phase)).c_str());
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%u", schedule.stage_count(phase)); // stages in the phase
        for (const ecs::SystemInfo& system : schedule.systems(phase)) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            bool enabled = system.enabled;
            if (ImGui::Checkbox(system.name.c_str(), &enabled)) {
                schedule.set_enabled(system.name, enabled); // flips a flag; the list stays
            }
            ImGui::TableNextColumn();
            if (system.enabled) {
                ImGui::Text("%u%s", system.stage + 1, system.access.declared() ? "" : " alone");
            }
            ImGui::TableNextColumn();
            ImGui::Text("%.3f", system.average_ms);
        }
    }
    ImGui::EndTable();
}

} // namespace plato::ui
