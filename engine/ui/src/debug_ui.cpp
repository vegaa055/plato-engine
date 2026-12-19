#include <plato/core/log.hpp>
#include <plato/core/profile.hpp>
#include <plato/platform/platform.hpp>
#include <plato/platform/window.hpp>
#include <plato/render/renderer.hpp>
#include <plato/ui/debug_ui.hpp>

#include <SDL3/SDL_events.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>
#include <implot.h>

namespace plato::ui {
namespace {

/// ImGui has one global context; Plato allows one DebugUi.
bool g_alive = false; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

void check_vk_result(VkResult result) {
    if (result != VK_SUCCESS) {
        PLATO_LOG_ERROR("ImGui Vulkan backend: {}", rhi::to_string(result));
    }
}

f32 srgb_to_linear(f32 c) {
    return c <= 0.04045F ? c / 12.92F : std::pow((c + 0.055F) / 1.055F, 2.4F);
}

ImGui_ImplVulkan_PipelineInfo pipeline_info(const VkFormat* format) {
    ImGui_ImplVulkan_PipelineInfo info{};
    info.PipelineRenderingCreateInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    info.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
    info.PipelineRenderingCreateInfo.pColorAttachmentFormats = format;
    return info;
}

} // namespace

void convert_style_to_linear() noexcept {
    for (ImVec4& color : ImGui::GetStyle().Colors) {
        color.x = srgb_to_linear(color.x);
        color.y = srgb_to_linear(color.y);
        color.z = srgb_to_linear(color.z);
    }
}

struct DebugUi::Impl final : render::Overlay {
    Platform* platform = nullptr;
    const rhi::Device* device = nullptr;
    VkFormat format = VK_FORMAT_UNDEFINED; ///< The backend's pipeline is built for this.
    bool frame_ready = false;              ///< end_frame ran; its draw data is unused.
    bool sdl_ready = false;
    bool vulkan_ready = false;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;

    ~Impl() override {
        if (platform != nullptr) {
            platform->set_raw_event_hook({});
        }
        if (vulkan_ready) {
            device->wait_idle(); // the backend frees buffers frames may still read
            ImGui_ImplVulkan_Shutdown();
        }
        if (sdl_ready) {
            ImGui_ImplSDL3_Shutdown();
        }
        if (ImPlot::GetCurrentContext() != nullptr) {
            ImPlot::DestroyContext();
        }
        if (ImGui::GetCurrentContext() != nullptr) {
            ImGui::DestroyContext();
        }
        g_alive = false;
    }

    void record(const render::OverlayTarget& target) override {
        PLATO_PROFILE_ZONE("ImGui render");
        if (!frame_ready) {
            return;
        }
        frame_ready = false;
        if (target.format != format) {
            // Never happens in practice (the swapchain keeps its format), so a full
            // wait is fine: the old pipeline may still be in use.
            device->wait_idle();
            format = target.format;
            ImGui_ImplVulkan_PipelineInfo info = pipeline_info(&format);
            ImGui_ImplVulkan_CreateMainPipeline(&info);
        }
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), target.cmd);
    }
};

Result<DebugUi> DebugUi::create(Platform& platform, const Window& window,
                                render::Renderer& renderer) {
    if (g_alive) {
        return fail(ErrorCode::AlreadyExists, "only one DebugUi can exist at a time");
    }
    if (!IMGUI_CHECKVERSION()) {
        return fail(ErrorCode::InvalidData, "Dear ImGui headers and library differ");
    }
    auto impl = std::make_unique<Impl>();
    g_alive = true;
    impl->device = &renderer.device();
    impl->format = renderer.color_format();

    ImGui::CreateContext();
    ImPlot::CreateContext();                            // its default style follows ImGui's colours
    ImPlot::GetStyle().FitPadding = ImVec2(0.0F, 0.1F); // lines clear of the top and bottom
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // no imgui.ini written into the working directory
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 4.0F;
    style.FrameRounding = 3.0F;
    style.Colors[ImGuiCol_WindowBg].w = 0.88F;
    convert_style_to_linear();
    const f32 scale = window.display_scale();
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;

    if (!ImGui_ImplSDL3_InitForVulkan(window.sdl_window())) {
        return fail(ErrorCode::Unknown, "ImGui SDL3 backend failed to start");
    }
    impl->sdl_ready = true;

    const rhi::Device& device = renderer.device();
    const u32 frames_in_flight = renderer.stats().frames_in_flight;
    ImGui_ImplVulkan_InitInfo init{};
    init.ApiVersion = VK_API_VERSION_1_3;
    init.Instance = device.instance();
    init.PhysicalDevice = device.physical_device();
    init.Device = device.device();
    init.QueueFamily = device.graphics_queue().family;
    init.Queue = device.graphics_queue().queue;
    init.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE + 8;
    // The backend cycles its vertex buffers through ImageCount sets: a set is reused
    // ImageCount frames later, so it must be at least the frames in flight.
    init.MinImageCount = 2;
    init.ImageCount = std::max(frames_in_flight, 2U);
    init.UseDynamicRendering = true;
    init.PipelineInfoMain = pipeline_info(&impl->format);
    init.CheckVkResultFn = check_vk_result;
    if (!ImGui_ImplVulkan_Init(&init)) {
        return fail(ErrorCode::GraphicsApi, "ImGui Vulkan backend failed to start");
    }
    impl->vulkan_ready = true;

    // Every SDL event goes to ImGui too; the platform layer still handles it.
    impl->platform = &platform;
    platform.set_raw_event_hook(
        [](const SDL_Event& event) { ImGui_ImplSDL3_ProcessEvent(&event); });

    PLATO_LOG_INFO("Debug UI ready: Dear ImGui {} (docking), display scale {:.2f}",
                   ImGui::GetVersion(), scale);
    return DebugUi(std::move(impl));
}

DebugUi::DebugUi(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
DebugUi::~DebugUi() = default;
DebugUi::DebugUi(DebugUi&& other) noexcept = default;
DebugUi& DebugUi::operator=(DebugUi&& other) noexcept = default;

void DebugUi::begin_frame() {
    PLATO_PROFILE_ZONE("ImGui new frame");
    impl_->frame_ready = false;
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
}

void DebugUi::end_frame() {
    PLATO_PROFILE_ZONE("ImGui build draw lists");
    ImGui::Render();
    impl_->frame_ready = true;
}

render::Overlay* DebugUi::overlay() noexcept {
    return impl_.get();
}

bool DebugUi::wants_mouse() const noexcept {
    return ImGui::GetIO().WantCaptureMouse;
}

bool DebugUi::wants_keyboard() const noexcept {
    return ImGui::GetIO().WantCaptureKeyboard;
}

void DebugUi::set_mouse_enabled(bool enabled) noexcept {
    ImGuiIO& io = ImGui::GetIO();
    if (enabled) {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
    } else {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
    }
}

} // namespace plato::ui
