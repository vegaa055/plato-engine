// Stats panel pieces. The ImGui test builds every section into draw lists without a
// window or GPU.
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/world.hpp>
#include <plato/render/renderer.hpp>
#include <plato/rhi/device.hpp>
#include <plato/ui/debug_ui.hpp>
#include <plato/ui/stats.hpp>

#include <doctest/doctest.h>

#include <vector>

#include <imgui.h>

using namespace plato;
using namespace plato::ui;

TEST_CASE("frame history keeps the newest values, oldest first") {
    FrameHistory history(4);
    CHECK(history.empty());
    CHECK(history.latest() == 0.0F);
    CHECK(history.average() == 0.0F);
    CHECK(history.percentile(0.99F) == 0.0F);

    history.push(1.0F);
    history.push(2.0F);
    CHECK(history.size() == 2);
    CHECK(history.offset() == 0); // not full: data starts at the oldest
    CHECK(history.latest() == 2.0F);
    CHECK(history.average() == doctest::Approx(1.5F));

    for (const f32 v : {3.0F, 4.0F, 5.0F, 6.0F}) {
        history.push(v);
    }
    CHECK(history.size() == 4);
    CHECK(history.capacity() == 4);
    CHECK(history.latest() == 6.0F);
    CHECK(history.minimum() == 3.0F);
    CHECK(history.maximum() == 6.0F);
    CHECK(history.average() == doctest::Approx(4.5F));
    // Full: the oldest value (3) is at offset().
    CHECK(history.data()[history.offset()] == 3.0F);

    history.clear();
    CHECK(history.empty());
    CHECK(history.latest() == 0.0F);
}

TEST_CASE("percentiles pick from the sorted values") {
    FrameHistory history(100);
    for (int i = 100; i >= 1; --i) {
        history.push(static_cast<f32>(i)); // 100 down to 1
    }
    CHECK(history.percentile(0.0F) == 1.0F);
    CHECK(history.percentile(1.0F) == 100.0F);
    CHECK(history.percentile(0.5F) == doctest::Approx(50.0F).epsilon(0.02));
    CHECK(history.percentile(0.99F) == 99.0F);
    CHECK(history.percentile(2.0F) == 100.0F); // clamped
}

TEST_CASE("bytes are formatted with binary units and three significant digits") {
    CHECK(format_bytes(0) == "0 B");
    CHECK(format_bytes(1023) == "1023 B");
    CHECK(format_bytes(1024) == "1.00 KiB");
    CHECK(format_bytes(1536) == "1.50 KiB");
    CHECK(format_bytes(3024) == "2.95 KiB");
    CHECK(format_bytes(20 * 1024 * 1024) == "20.0 MiB");
    CHECK(format_bytes(u64{11} * 1024 * 1024 * 1024) == "11.0 GiB");
    CHECK(format_bytes(u64{300} * 1024 * 1024) == "300 MiB");
}

TEST_CASE("every stats section builds without a window or GPU") {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280.0F, 720.0F);
    io.DeltaTime = 1.0F / 60.0F;
    // No renderer backend: let ImGui build the font atlas itself and report it as a
    // texture request in the draw data.
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    ImGui::StyleColorsDark();
    const ImVec4 before = ImGui::GetStyle().Colors[ImGuiCol_Text];
    convert_style_to_linear();
    // Linear values are darker except at 0 and 1.
    const ImVec4 grey = ImGui::GetStyle().Colors[ImGuiCol_TextDisabled];
    CHECK(ImGui::GetStyle().Colors[ImGuiCol_Text].x == doctest::Approx(before.x));
    CHECK(grey.x < 0.5F);

    FrameHistory frames;
    FrameHistory gpu;
    for (int i = 0; i < 300; ++i) {
        frames.push(16.0F + static_cast<f32>(i % 5));
        gpu.push(0.5F);
    }
    render::RendererStats stats;
    stats.width = 1280;
    stats.height = 720;
    stats.gpu_frame_ms = 0.5;
    stats.gpu_zones = {{.name = "Sky", .milliseconds = 0.4},
                       {.name = "Meshes", .milliseconds = 0.1}};
    const std::vector<rhi::MemoryHeapStats> heaps = {{.size = u64{11} << 30,
                                                      .budget = u64{10} << 30,
                                                      .usage = u64{80} << 20,
                                                      .allocated_bytes = u64{36} << 20,
                                                      .used_bytes = u64{4} << 20,
                                                      .allocations = 7,
                                                      .device_local = true},
                                                     {.size = u64{16} << 30,
                                                      .budget = u64{8} << 30,
                                                      .usage = u64{1} << 20,
                                                      .allocated_bytes = 0,
                                                      .used_bytes = 0,
                                                      .allocations = 0,
                                                      .device_local = false}};

    ecs::World world;
    static_cast<void>(world.create());
    ecs::Schedule schedule;
    schedule.add(ecs::Phase::Sim, "Nothing", [](ecs::World&, const ecs::SystemContext&) {});
    schedule.run(ecs::Phase::Sim, world, {});

    for (int frame = 0; frame < 2; ++frame) {
        ImGui::NewFrame();
        ImGui::Begin("Stats");
        frame_time_section(frames, gpu, 60.0);
        gpu_timings_section(stats);
        ImGui::SetNextItemOpen(true); // collapsed by default
        renderer_section(stats);
        ImGui::SetNextItemOpen(true);
        gpu_memory_section(heaps);
        world_section(world, schedule);
        // An empty profile shows a note instead of a table.
        gpu_timings_section(render::RendererStats{});
        ImGui::End();
        ImGui::Render();
    }
    const ImDrawData* draw_data = ImGui::GetDrawData();
    REQUIRE(draw_data != nullptr);
    CHECK(draw_data->Valid);
    CHECK(draw_data->TotalVtxCount > 0);
    ImGui::DestroyContext();
}
