// Sandbox: the interactive test-bed.
//
// A small scene simulated at a fixed 60 Hz: a cube spinning at the origin (its
// orientation integrated from an angular velocity), a field of boxes for reference, a
// big box 20 km away (reverse-Z keeps depth precise out there), and a tiny Newtonian
// "ship" (no friction: it keeps drifting) steered by input actions. A free-fly camera
// looks at it all over a procedural sky; the deep-space colour leans toward the ship's
// direction of travel. A stats panel (Dear ImGui; F1 hides it) shows frame and GPU
// times per pass, GPU memory, the renderer's counters, the simulation and the camera.
// It demonstrates the main-loop pattern:
//   - held inputs (thrust) are sampled once per frame into a controls value,
//   - one-off presses (boost, reset) become commands the next tick consumes once,
//   - render interpolates between the last two simulation states with alpha,
//   - the camera moves in real time, so it still flies while the simulation is paused.
//
// Camera: hold the right mouse button to fly (mouse looks, WASD moves, Q/E down/up,
// Shift faster, wheel changes speed); gamepad right stick looks. F follows the ship.
// Otherwise WASD / left stick thrust the ship.
//
//   sandbox                        windowed
//   sandbox --headless             no window: 10 simulated seconds of full thrust,
//                                  as fast as possible, checked against the exact answer
//   sandbox --headless --realtime  same, paced to real time
//   sandbox --ticks N | --frames N stop after N ticks / frames
//
// Rendering options (windowed):
//   --gpu N | --gpu NAME | --gpu integrated   choose a GPU (default: the fastest)
//   --validation | --no-validation           Vulkan validation (default: on in Debug)
//   --no-sync-validation                     skip the barrier checks (faster)
//   --no-vsync                               present as fast as possible (V toggles)
//   --frames-in-flight N                     1-4, default 2
//   --resize-stress                          resize, minimize and restore the window
//                                            and toggle vsync on a schedule, to test
//                                            swapchain rebuilds (use with --frames N)
//   --no-hot-reload                          don't watch shader sources
//   --no-ui                                  no debug UI
//
// Shader hot reload: while the sandbox runs, edit engine/render/shaders/*.slang and save;
// the scene updates within a second. A compile error is logged and the previous
// shader kept.
//
// Profiling: build with the relwithdebinfo preset (Tracy) and connect the Tracy
// profiler; capture a frame in RenderDoc to see each pass as a labelled region.
//
// A windowed run exits with a failure code if the validation layer reported errors.

#include <plato/core/log.hpp>
#include <plato/core/math.hpp>
#include <plato/core/units.hpp>
#include <plato/core/version.hpp>
#include <plato/platform/actions.hpp>
#include <plato/platform/platform.hpp>
#include <plato/platform/window.hpp>
#include <plato/render/renderer.hpp>
#include <plato/runtime/main_loop.hpp>
#include <plato/ui/debug_ui.hpp>
#include <plato/ui/stats.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <imgui.h>

namespace {

using namespace plato;
using namespace plato::literals;

// --- Command line ----------------------------------------------------------------

#if defined(NDEBUG)
constexpr bool validation_by_default = false;
#else
constexpr bool validation_by_default = true;
#endif

struct Options {
    bool headless = false;
    bool realtime = false;
    u64 ticks = 0;
    u64 frames = 0;
    bool validation = validation_by_default;
    bool sync_validation = true;
    bool vsync = true;
    u32 frames_in_flight = 2;
    bool resize_stress = false;
    bool hot_reload = true;
    bool ui = true;
    std::string gpu;
};

std::optional<u64> parse_count(std::string_view text) {
    u64 value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value == 0) {
        return std::nullopt;
    }
    return value;
}

Options parse_options(std::span<char*> args) {
    Options options;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg(args[i]);
        const bool has_value = i + 1 < args.size();
        if (arg == "--headless") {
            options.headless = true;
        } else if (arg == "--realtime") {
            options.realtime = true;
        } else if (arg == "--validation" || arg == "--no-validation") {
            options.validation = arg == "--validation";
        } else if (arg == "--no-sync-validation") {
            options.sync_validation = false;
        } else if (arg == "--no-vsync") {
            options.vsync = false;
        } else if (arg == "--gpu" && has_value) {
            options.gpu = args[++i];
        } else if (arg == "--resize-stress") {
            options.resize_stress = true;
        } else if (arg == "--no-hot-reload") {
            options.hot_reload = false;
        } else if (arg == "--no-ui") {
            options.ui = false;
        } else if (arg == "--frames-in-flight" && has_value) {
            const std::string_view text(args[++i]);
            if (const auto count = parse_count(text); count && *count <= 4) {
                options.frames_in_flight = static_cast<u32>(*count);
            } else {
                PLATO_LOG_WARN("Ignoring invalid --frames-in-flight value '{}' (1-4)", text);
            }
        } else if ((arg == "--ticks" || arg == "--frames") && has_value) {
            const std::string_view text(args[++i]);
            if (const auto count = parse_count(text)) {
                (arg == "--ticks" ? options.ticks : options.frames) = *count;
            } else {
                PLATO_LOG_WARN("Ignoring invalid {} value '{}'", arg, text);
            }
        } else {
            PLATO_LOG_WARN("Ignoring unknown argument '{}'", arg);
        }
    }
    return options;
}

// --- Input -----------------------------------------------------------------------

constexpr ActionId quit_action = "app.quit"_action;
constexpr ActionId pause_action = "sim.pause"_action;
constexpr ActionId step_action = "sim.step"_action;
constexpr ActionId faster_action = "sim.faster"_action;
constexpr ActionId slower_action = "sim.slower"_action;
constexpr ActionId reset_action = "ship.reset"_action;
constexpr ActionId boost_action = "ship.boost"_action;
constexpr ActionId thrust_x_action = "ship.thrust_x"_action;
constexpr ActionId thrust_y_action = "ship.thrust_y"_action;
constexpr ActionId vsync_action = "render.vsync"_action;
constexpr ActionId stats_action = "ui.stats"_action;
constexpr ActionId fly_action = "camera.fly"_action;
constexpr ActionId follow_action = "camera.follow"_action;
constexpr ActionId move_x_action = "camera.move_x"_action;
constexpr ActionId move_y_action = "camera.move_y"_action;
constexpr ActionId move_z_action = "camera.move_z"_action;
constexpr ActionId fast_action = "camera.fast"_action;
constexpr ActionId speed_action = "camera.speed"_action;
constexpr ActionId mouse_x_action = "camera.mouse_x"_action;
constexpr ActionId mouse_y_action = "camera.mouse_y"_action;
constexpr ActionId stick_x_action = "camera.stick_x"_action;
constexpr ActionId stick_y_action = "camera.stick_y"_action;

ActionMap make_actions() {
    ActionMap actions;
    actions.bind("app.quit", KeyBinding{.key = Key::Escape});
    actions.bind("app.quit", GamepadButtonBinding{.button = GamepadButton::Back});
    actions.bind("sim.pause", KeyBinding{.key = Key::P});
    actions.bind("sim.pause", GamepadButtonBinding{.button = GamepadButton::Start});
    actions.bind("sim.step", KeyBinding{.key = Key::Period});
    actions.bind("sim.faster", KeyBinding{.key = Key::RightBracket});
    actions.bind("sim.slower", KeyBinding{.key = Key::LeftBracket});
    actions.bind("render.vsync", KeyBinding{.key = Key::V});
    actions.bind("ui.stats", KeyBinding{.key = Key::F1});
    actions.bind("ship.reset", KeyBinding{.key = Key::R});
    actions.bind("ship.boost", KeyBinding{.key = Key::Space});
    actions.bind("ship.boost", GamepadButtonBinding{.button = GamepadButton::South});
    actions.bind("ship.thrust_x", KeyAxisBinding{.negative = Key::A, .positive = Key::D});
    actions.bind("ship.thrust_x", GamepadAxisBinding{.axis = GamepadAxis::LeftX});
    actions.bind("ship.thrust_y", KeyAxisBinding{.negative = Key::S, .positive = Key::W});
    // SDL reports stick-up as negative Y; flip it so "forward" is positive.
    actions.bind("ship.thrust_y", GamepadAxisBinding{.axis = GamepadAxis::LeftY, .scale = -1.0F});

    // Camera. WASD drive the ship unless the right mouse button is held.
    actions.bind("camera.fly", MouseButtonBinding{.button = MouseButton::Right});
    actions.bind("camera.follow", KeyBinding{.key = Key::F});
    actions.bind("camera.move_x", KeyAxisBinding{.negative = Key::A, .positive = Key::D});
    actions.bind("camera.move_y", KeyAxisBinding{.negative = Key::Q, .positive = Key::E});
    actions.bind("camera.move_z", KeyAxisBinding{.negative = Key::S, .positive = Key::W});
    actions.bind("camera.fast", KeyBinding{.key = Key::LeftShift});
    actions.bind("camera.speed", MouseAxisBinding{.axis = MouseAxis::WheelY});
    actions.bind("camera.mouse_x", MouseAxisBinding{.axis = MouseAxis::X});
    actions.bind("camera.mouse_y", MouseAxisBinding{.axis = MouseAxis::Y});
    actions.bind("camera.stick_x", GamepadAxisBinding{.axis = GamepadAxis::RightX});
    actions.bind("camera.stick_y", GamepadAxisBinding{.axis = GamepadAxis::RightY});
    return actions;
}

// --- Resize stress test -------------------------------------------------------------

/// Drives the window through resizes, minimize/restore and vsync changes, a few frames
/// apart, so every swapchain-rebuild path runs many times under validation.
class ResizeStress {
public:
    void step(Window& window, render::Renderer& renderer, u64 frame) {
        if (frame % frames_per_step != 0) {
            return;
        }
        const u64 k = frame / frames_per_step;
        if (window.minimized()) {
            window.restore();
            ++restores_;
        } else if (k % 8 == 7) {
            window.minimize();
            ++minimizes_;
        } else if (k % 13 == 6) {
            renderer.set_vsync(!renderer.vsync());
            ++vsync_toggles_;
        } else {
            window.set_size(sizes[k % sizes.size()]);
            ++resizes_;
        }
    }

    void report() const {
        PLATO_LOG_INFO("Resize stress: {} resizes, {} minimizes, {} restores, {} vsync toggles",
                       resizes_, minimizes_, restores_, vsync_toggles_);
    }

private:
    static constexpr u64 frames_per_step = 4;
    static constexpr std::array sizes{ivec2(1280, 720), ivec2(640, 360),  ivec2(1600, 900),
                                      ivec2(320, 200),  ivec2(1024, 768), ivec2(800, 800),
                                      ivec2(1920, 400), ivec2(400, 1000)};
    u32 resizes_ = 0;
    u32 minimizes_ = 0;
    u32 restores_ = 0;
    u32 vsync_toggles_ = 0;
};

// --- The scene -----------------------------------------------------------------------

constexpr f64 ship_mass = 1.0_tonne;
constexpr f64 max_thrust = 2000.0; // newtons -> 2 m/s^2 at full thrust
constexpr f64 boost_delta_v = 10.0_mps;

/// Radians per pixel of mouse motion, and per second at full stick.
constexpr f32 mouse_look_rate = 0.0025F;
constexpr f32 stick_look_rate = 2.5F;

struct ShipState {
    dvec3 position{0.0, -6.0, 0.0};
    dvec3 velocity{0.0};
};

/// The spinning cube: an orientation integrated from a constant angular velocity.
struct SpinState {
    dquat orientation{1.0, 0.0, 0.0, 0.0};
};

enum class ShipCommand : u8 { Boost, Reset };

/// The meshes the scene draws, uploaded once at start-up.
struct SceneMeshes {
    render::MeshHandle cube; ///< A different colour on each face.
    render::MeshHandle box;  ///< White unit cube, tinted per instance.
    render::MeshHandle ship;
};

std::optional<SceneMeshes> create_scene_meshes(render::Renderer& renderer) {
    const vec3 face_colors[6] = {{0.9F, 0.2F, 0.15F},  {0.25F, 0.9F, 0.9F}, // +x red, -x cyan
                                 {0.25F, 0.85F, 0.2F}, {0.9F, 0.3F, 0.85F}, // +y green, -y magenta
                                 {0.2F, 0.35F, 0.95F}, {0.95F, 0.85F, 0.2F}}; // +z blue, -z yellow
    auto cube = renderer.create_mesh(render::make_box(vec3(1.0F), face_colors), "Cube");
    auto box = renderer.create_mesh(render::make_box(vec3(0.5F), vec3(1.0F)), "Box");
    auto ship = renderer.create_mesh(
        render::make_box(vec3(0.35F, 0.8F, 0.2F), vec3(0.85F, 0.8F, 0.7F)), "Ship");
    for (const auto* created : {&cube, &box, &ship}) {
        if (!*created) {
            PLATO_LOG_FATAL("Could not create the scene's meshes: {}", created->error());
            return std::nullopt;
        }
    }
    return SceneMeshes{.cube = *cube, .box = *box, .ship = *ship};
}

/// Boxes scattered around the origin, for a sense of depth and motion. Deterministic.
std::vector<render::MeshInstance> make_box_field(render::MeshHandle box) {
    u64 seed = 0x9E3779B97F4A7C15ULL;
    const auto random = [&seed] { // splitmix64, mapped to [0, 1)
        seed += 0x9E3779B97F4A7C15ULL;
        u64 z = seed;
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        return static_cast<f64>((z ^ (z >> 31U)) >> 11U) * 0x1.0p-53;
    };

    std::vector<render::MeshInstance> field;
    for (int i = 0; i < 400; ++i) {
        const dvec3 position(random() * 2.0 - 1.0, random() * 2.0 - 1.0, random() * 2.0 - 1.0);
        if (glm::length(position) > 1.0 || glm::length(position) < 0.1) {
            continue; // a ball, with room left around the spinning cube
        }
        const dvec3 axis = glm::normalize(dvec3(random() - 0.5, random() - 0.5, random() - 0.5));
        const f64 size = 0.4 + 2.0 * random() * random();
        const auto shade = static_cast<f32>(0.35 + 0.5 * random());
        field.push_back({.mesh = box,
                         .position = position * 120.0,
                         .orientation = glm::angleAxis(random() * 6.28, axis),
                         .scale = dvec3(size, size * (0.5 + random()), size),
                         .tint = vec3(shade, shade * 0.95F, shade * 0.9F)});
    }
    // Something big and far away: 2 km across, 20 km out.
    field.push_back({.mesh = box,
                     .position = dvec3(-8000.0, 3000.0, -18000.0),
                     .orientation = glm::angleAxis(0.6, glm::normalize(dvec3(1.0, 2.0, 0.5))),
                     .scale = dvec3(2000.0),
                     .tint = vec3(0.55F, 0.5F, 0.6F)});
    return field;
}

class SandboxApp final : public Application {
public:
    SandboxApp(Window* window, render::Renderer* renderer, ui::DebugUi* debug_ui,
               std::optional<SceneMeshes> meshes, ActionMap actions, bool scripted,
               std::optional<ResizeStress> stress)
        : window_(window)
        , renderer_(renderer)
        , ui_(debug_ui)
        , meshes_(meshes)
        , actions_(std::move(actions))
        , scripted_(scripted)
        , stress_(stress) {
        camera_.position = dvec3(0.0, 2.0, 20.0);
        controller_.look_at(camera_, dvec3(0.0, -1.0, 0.0));
        if (meshes_) {
            field_ = make_box_field(meshes_->box);
        }
    }

    void update(const Frame& frame) override {
        if (scripted_) {
            thrust_ = dvec3(1.0, 0.0, 0.0); // headless run: full thrust along +x
            return;
        }

        // Input the debug UI is using is not the game's. While the mouse flies the
        // camera, the UI ignores it instead.
        InputState input = frame.input;
        if (ui_ != nullptr) {
            const bool flying = window_ != nullptr && window_->relative_mouse_mode();
            ui_->set_mouse_enabled(!flying);
            if (ui_->wants_keyboard()) {
                input.hide_keyboard();
            }
            if (!flying && ui_->wants_mouse()) {
                input.hide_mouse();
            }
        }
        actions_.update(input);
        FixedStepClock& clock = frame.loop.clock();
        if (actions_.pressed(stats_action)) {
            show_stats_ = !show_stats_;
        }

        if (actions_.pressed(quit_action)) {
            frame.loop.request_quit();
        }
        if (actions_.pressed(pause_action)) {
            clock.set_paused(!clock.paused());
            PLATO_LOG_INFO("Simulation {}", clock.paused() ? "paused" : "resumed");
        }
        if (actions_.pressed(step_action) && clock.paused()) {
            clock.step_once();
        }
        if (renderer_ != nullptr && actions_.pressed(vsync_action)) {
            renderer_->set_vsync(!renderer_->vsync());
            PLATO_LOG_INFO("Vsync {}", renderer_->vsync() ? "on" : "off");
        }
        if (stress_ && window_ != nullptr && renderer_ != nullptr) {
            stress_->step(*window_, *renderer_, frame.index);
        }
        if (actions_.pressed(faster_action) || actions_.pressed(slower_action)) {
            const f64 factor = actions_.pressed(faster_action) ? 2.0 : 0.5;
            clock.set_time_scale(std::clamp(clock.time_scale() * factor, 1.0 / 16.0, 64.0));
            PLATO_LOG_INFO("Time scale x{}", clock.time_scale());
        }

        const bool flying = update_camera(frame.real_dt);

        // Edges become commands, consumed exactly once by the next tick.
        if (actions_.pressed(boost_action)) {
            commands_.push_back(ShipCommand::Boost);
        }
        if (actions_.pressed(reset_action)) {
            commands_.push_back(ShipCommand::Reset);
        }

        // Held input is sampled; every tick this frame reads the same value. While the
        // camera flies, the keys are the camera's (the stick still steers the ship).
        thrust_ = dvec3(static_cast<f64>(actions_.value(thrust_x_action)),
                        static_cast<f64>(actions_.value(thrust_y_action)), 0.0);
        if (flying) {
            thrust_ = dvec3(0.0);
        }
        if (glm::length(thrust_) > 1.0) {
            thrust_ = glm::normalize(thrust_);
        }
    }

    void simulate(const Tick& tick) override {
        for (const ShipCommand command : commands_) {
            switch (command) {
            case ShipCommand::Boost: {
                const dvec3 direction =
                    glm::length(thrust_) > 0.0 ? glm::normalize(thrust_) : dvec3(0.0, 1.0, 0.0);
                current_.velocity += direction * boost_delta_v;
                break;
            }
            case ShipCommand::Reset: current_ = {}; break;
            }
        }
        commands_.clear();

        // Semi-implicit (symplectic) Euler: velocity first, then position.
        previous_ = current_;
        const dvec3 acceleration = thrust_ * (max_thrust / ship_mass);
        current_.velocity += acceleration * tick.dt;
        current_.position += current_.velocity * tick.dt;

        // dq/dt = 1/2 w q, with w the angular velocity (rad/s, world frame) as a
        // quaternion. Exact for a constant w over one tick: rotate by |w| dt about w.
        previous_spin_ = spin_;
        const dvec3 angular_velocity(0.3, 0.8, 0.15);
        const f64 angle = glm::length(angular_velocity) * tick.dt;
        spin_.orientation = glm::normalize(glm::angleAxis(angle, glm::normalize(angular_velocity)) *
                                           spin_.orientation);
    }

    void render(const Frame& frame) override {
        // Interpolate between the last two ticks for smooth display at any frame rate.
        const dvec3 shown = glm::mix(previous_.position, current_.position, frame.alpha);
        const dvec3 velocity = glm::mix(previous_.velocity, current_.velocity, frame.alpha);
        const dquat spin = glm::slerp(previous_spin_.orientation, spin_.orientation, frame.alpha);
        ship_shown_ = shown;

        if (renderer_ != nullptr) {
            render::Camera view_camera = camera_;
            if (follow_) {
                view_camera.position += shown; // the camera's position is relative to the ship
            }
            instances_.assign(field_.begin(), field_.end());
            if (meshes_) {
                instances_.push_back({.mesh = meshes_->cube, .orientation = spin});
                instances_.push_back({.mesh = meshes_->ship, .position = shown});
            }
            render::Overlay* overlay = nullptr;
            if (ui_ != nullptr) {
                ui_->begin_frame();
                build_ui(frame, shown);
                ui_->end_frame();
                overlay = ui_->overlay();
            }
            const auto drawn = renderer_->draw({.camera = view_camera,
                                                .meshes = instances_,
                                                .time = frame.loop.clock().sim_time(),
                                                .background_color = space_color(velocity),
                                                .nebula_tint = {0.20F, 0.08F, 0.30F, 0.5F},
                                                .overlay = overlay});
            frame_history_.push(static_cast<f32>(frame.real_dt * 1000.0));
            gpu_history_.push(static_cast<f32>(renderer_->stats().gpu_frame_ms));
            if (!drawn) {
                PLATO_LOG_FATAL("Rendering failed: {}", drawn.error());
                render_failed_ = true;
                frame.loop.request_quit();
                return;
            }
        }

        title_timer_ += frame.real_dt;
        if (window_ == nullptr || title_timer_ < 0.1) {
            return; // ten title updates a second is plenty
        }
        title_timer_ = 0.0;
        const FixedStepClock& clock = frame.loop.clock();
        const LoopStats& stats = frame.loop.stats();
        const std::string status =
            clock.paused() ? " [paused]" : std::format(" x{}", clock.time_scale());
        const dvec3 eye = follow_ ? camera_.position + shown : camera_.position;
        window_->set_title(std::format(
            "Plato sandbox | t {:.2f} s{} | ship ({:+.1f}, {:+.1f}) m, ({:+.1f}, {:+.1f}) m/s "
            "| camera ({:+.0f}, {:+.0f}, {:+.0f}) {:.0f} m/s{} | {:.0f} fps",
            clock.sim_time(), status, shown.x, shown.y, current_.velocity.x, current_.velocity.y,
            eye.x, eye.y, eye.z, controller_.speed, follow_ ? " following" : "",
            stats.frames_per_second));
    }

    [[nodiscard]] const ShipState& state() const noexcept { return current_; }
    [[nodiscard]] bool render_failed() const noexcept { return render_failed_; }
    [[nodiscard]] const std::optional<ResizeStress>& stress() const noexcept { return stress_; }

private:
    /// The stats panel: engine sections from plato::ui, then the sandbox's own.
    void build_ui(const Frame& frame, const dvec3& ship) {
        if (show_demo_) {
            ImGui::ShowDemoWindow(&show_demo_);
        }
        if (!show_stats_) {
            return;
        }
        const f32 scale = ImGui::GetStyle().FontScaleDpi;
        ImGui::SetNextWindowPos(ImVec2(10.0F * scale, 10.0F * scale), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(380.0F * scale, 0.0F), ImGuiCond_FirstUseEver);
        if (!ImGui::Begin("Stats (F1)", &show_stats_)) {
            ImGui::End();
            return;
        }
        const render::RendererStats stats = renderer_->stats();
        const LoopStats& loop = frame.loop.stats();
        ImGui::TextDisabled("Plato %s on %s", std::string(version_string).c_str(),
                            renderer_->device().gpu().name.c_str());

        ui::frame_time_section(frame_history_, gpu_history_, loop.frames_per_second);
        ImGui::Text("CPU %.2f ms/frame incl. GPU wait, %.3f ms/tick", loop.frame_work_ms,
                    loop.tick_ms);
        bool vsync = renderer_->vsync();
        if (ImGui::Checkbox("vsync (V)", &vsync)) {
            renderer_->set_vsync(vsync);
        }
        ui::gpu_timings_section(stats);
        ui::renderer_section(stats);
        ui::gpu_memory_section(renderer_->device().memory_heaps());

        if (ImGui::CollapsingHeader("Simulation", ImGuiTreeNodeFlags_DefaultOpen)) {
            FixedStepClock& clock = frame.loop.clock();
            bool paused = clock.paused();
            if (ImGui::Checkbox("paused (P)", &paused)) {
                clock.set_paused(paused);
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(!clock.paused());
            if (ImGui::Button("step (.)")) {
                clock.step_once();
            }
            ImGui::EndDisabled();
            ImGui::Text("t = %.2f s, time scale x%g, %.0f ticks/s", clock.sim_time(),
                        clock.time_scale(), loop.ticks_per_second);
            ImGui::Text("ship  (%+.2f, %+.2f) m  (%+.2f, %+.2f) m/s", ship.x, ship.y,
                        current_.velocity.x, current_.velocity.y);
            if (ImGui::Button("reset ship (R)")) {
                commands_.push_back(ShipCommand::Reset);
            }
        }
        if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
            const dvec3 eye = follow_ ? camera_.position + ship : camera_.position;
            ImGui::Text("position (%.1f, %.1f, %.1f) m", eye.x, eye.y, eye.z);
            ImGui::Text("yaw %.1f, pitch %.1f deg", glm::degrees(controller_.yaw()),
                        glm::degrees(controller_.pitch()));
            constexpr f64 min_speed = 0.5;
            constexpr f64 max_speed = 20000.0;
            ImGui::SliderScalar("speed (wheel)", ImGuiDataType_Double, &controller_.speed,
                                &min_speed, &max_speed, "%.1f m/s", ImGuiSliderFlags_Logarithmic);
            bool follow = follow_;
            if (ImGui::Checkbox("follow the ship (F)", &follow)) {
                set_follow(follow);
            }
            ImGui::TextDisabled("Hold the right mouse button to fly");
        }
        ImGui::Checkbox("ImGui demo window", &show_demo_);
        ImGui::End();
    }

    void set_follow(bool follow) {
        if (follow == follow_) {
            return;
        }
        follow_ = follow;
        // Keep the view where it is: switch between world and ship-relative positions.
        camera_.position += follow_ ? -ship_shown_ : ship_shown_;
        PLATO_LOG_INFO("Camera {} the ship", follow_ ? "follows" : "stops following");
    }

    /// Fly the camera this frame (real time). Returns whether the mouse is flying it,
    /// in which case the movement keys belong to the camera.
    bool update_camera(f64 real_dt) {
        if (actions_.pressed(follow_action)) {
            set_follow(!follow_);
        }
        if (window_ != nullptr && actions_.pressed(fly_action)) {
            window_->set_relative_mouse_mode(true);
        }
        if (window_ != nullptr && actions_.released(fly_action)) {
            window_->set_relative_mouse_mode(false);
        }
        const bool flying = actions_.down(fly_action);

        render::FreeFlyController::Controls controls;
        const auto dt = static_cast<f32>(real_dt);
        // Gamepad stick: up is negative, and pushing up should look up.
        controls.look = vec2(actions_.value(stick_x_action), -actions_.value(stick_y_action)) *
                        (stick_look_rate * dt);
        if (flying) {
            // Screen y grows downward; moving the mouse up looks up.
            controls.look += vec2(actions_.value(mouse_x_action), -actions_.value(mouse_y_action)) *
                             mouse_look_rate;
            controls.move = vec3(actions_.value(move_x_action), actions_.value(move_y_action),
                                 actions_.value(move_z_action));
            controls.boost = actions_.down(fast_action) ? 5.0F : 1.0F;
            if (const f32 wheel = actions_.value(speed_action); wheel != 0.0F) {
                controller_.speed = std::clamp(
                    controller_.speed * std::pow(1.25, static_cast<f64>(wheel)), 0.5, 20000.0);
            }
        }
        controller_.update(camera_, controls, real_dt);
        return flying;
    }

    /// Deep-space navy at rest; the faster the ship goes, the more the colour leans
    /// toward its direction of travel (red/green from x/y). Kept dark so the stars stand
    /// out. Linear RGB.
    static vec4 space_color(const dvec3& velocity) {
        const vec3 rest(0.004F, 0.006F, 0.02F);
        const f64 speed = glm::length(velocity);
        if (speed < 1e-9) {
            return {rest, 1.0F};
        }
        const dvec3 direction = velocity / speed;
        const vec3 heading(static_cast<f32>(0.5 + 0.5 * direction.x),
                           static_cast<f32>(0.5 + 0.5 * direction.y), 0.6F);
        const auto amount = static_cast<f32>(1.0 - std::exp(-speed / 25.0));
        return {glm::mix(rest, heading * 0.06F, amount), 1.0F};
    }

    Window* window_;
    render::Renderer* renderer_;
    ui::DebugUi* ui_;
    bool show_stats_ = true;
    bool show_demo_ = false;
    ui::FrameHistory frame_history_;
    ui::FrameHistory gpu_history_;
    std::optional<SceneMeshes> meshes_;
    bool render_failed_ = false;
    ActionMap actions_;
    bool scripted_;
    std::optional<ResizeStress> stress_;
    dvec3 thrust_{0.0}; ///< -1..1 per axis, sampled each frame.
    std::vector<ShipCommand> commands_;
    ShipState previous_;
    ShipState current_;
    SpinState previous_spin_;
    SpinState spin_;

    render::Camera camera_;
    render::FreeFlyController controller_;
    bool follow_ = false;
    dvec3 ship_shown_{0.0};
    std::vector<render::MeshInstance> field_;
    std::vector<render::MeshInstance> instances_; ///< This frame's draw list.
    f64 title_timer_ = 0.0;
};

/// The headless run is constant acceleration from rest: x(t) = a t^2 / 2 exactly.
/// Semi-implicit Euler overshoots by a * dt * t / 2, a known, first-order error.
void report_headless_check(const ShipState& state, const RunSummary& summary, f64 dt) {
    const f64 a = max_thrust / ship_mass;
    const f64 t = summary.sim_seconds;
    const f64 exact = 0.5 * a * t * t;
    const f64 predicted_error = 0.5 * a * dt * t;
    PLATO_LOG_INFO("Headless check after {:.2f} simulated s:", t);
    PLATO_LOG_INFO("  position x  {:.6f} m   exact {:.6f} m   error {:+.6f} m", state.position.x,
                   exact, state.position.x - exact);
    PLATO_LOG_INFO("  expected Euler error {:+.6f} m; velocity {:.6f} m/s (exact {:.6f})",
                   predicted_error, state.velocity.x, a * t);
}

} // namespace

int main(int argc, char** argv) {
    log::add_console_sink();
    const Options options = parse_options(std::span(argv, static_cast<std::size_t>(argc)));
    PLATO_LOG_INFO("Plato Engine {} sandbox ({})", version_string,
                   options.headless ? "headless" : "windowed");

    auto platform = Platform::create(
        {.app_name = "Plato sandbox", .video = !options.headless, .gamepads = !options.headless});
    if (!platform) {
        PLATO_LOG_FATAL("Could not start the platform layer: {}", platform.error());
        return EXIT_FAILURE;
    }

    std::optional<Window> window;
    if (!options.headless) {
        auto created = Window::create(*platform, {.title = "Plato sandbox", .vulkan = true});
        if (!created) {
            PLATO_LOG_FATAL("Could not open a window: {}", created.error());
            return EXIT_FAILURE;
        }
        window.emplace(std::move(*created));
    }

    std::optional<render::Renderer> renderer;
    if (window) {
        auto created = render::Renderer::create(
            *window, {.device = {.app_name = "Plato sandbox",
                                 .validation = options.validation,
                                 .synchronization_validation = options.sync_validation,
                                 .gpu = rhi::parse_gpu_preference(options.gpu)},
                      .vsync = options.vsync,
                      .frames_in_flight = options.frames_in_flight,
                      .shader_directory = {},
                      .shader_hot_reload = options.hot_reload});
        if (!created) {
            PLATO_LOG_FATAL("Could not start the renderer: {}", created.error());
            return EXIT_FAILURE;
        }
        renderer.emplace(std::move(*created));
        PLATO_LOG_INFO("Controls: WASD / left stick thrust, Space boost, R reset, P pause,");
        PLATO_LOG_INFO("          . single step, [ ] time scale, V vsync, Esc quit;");
        PLATO_LOG_INFO("          hold right mouse to fly: mouse look, WASD/QE move, Shift fast,");
        PLATO_LOG_INFO("          wheel speed; right stick looks; F follows the ship;");
        PLATO_LOG_INFO("          F1 stats panel");
    }

    // Declared after the renderer, so destroyed before it.
    std::optional<ui::DebugUi> debug_ui;
    if (renderer && options.ui) {
        auto created = ui::DebugUi::create(*platform, *window, *renderer);
        if (!created) {
            PLATO_LOG_FATAL("Could not start the debug UI: {}", created.error());
            return EXIT_FAILURE;
        }
        debug_ui.emplace(std::move(*created));
    }

    std::optional<SceneMeshes> meshes;
    if (renderer) {
        meshes = create_scene_meshes(*renderer);
        if (!meshes) {
            return EXIT_FAILURE;
        }
    }

    const MainLoopConfig config{
        .mode = options.headless ? LoopMode::Headless : LoopMode::Windowed,
        .headless_pacing =
            options.realtime ? HeadlessPacing::RealTime : HeadlessPacing::AsFastAsPossible,
        .max_frames = options.frames,
        .max_ticks = options.ticks != 0 ? options.ticks : (options.headless ? 600 : 0),
    };
    MainLoop loop(*platform, config);
    SandboxApp app(window ? &*window : nullptr, renderer ? &*renderer : nullptr,
                   debug_ui ? &*debug_ui : nullptr, meshes, make_actions(), options.headless,
                   options.resize_stress && window ? std::optional<ResizeStress>(ResizeStress{})
                                                   : std::nullopt);

    const RunSummary summary = loop.run(app);
    PLATO_LOG_INFO("Ran {} frames and {} ticks: {:.2f} simulated s in {:.3f} real s",
                   summary.frames, summary.ticks, summary.sim_seconds, summary.real_seconds);
    if (options.headless) {
        report_headless_check(app.state(), summary, loop.clock().tick_seconds());
    }

    bool ok = !app.render_failed();
    if (renderer) {
        const rhi::ValidationCounts counts = renderer->device().validation_counts();
        const render::RendererStats stats = renderer->stats();
        PLATO_LOG_INFO("Presented {} frames, skipped {}, {} swapchain rebuilds, {} frames in "
                       "flight, {} deletions pending",
                       stats.frames_presented, stats.frames_skipped, stats.swapchain_rebuilds,
                       stats.frames_in_flight, stats.pending_deletions);
        PLATO_LOG_INFO("Shader reloads: {} applied, {} rejected", stats.shader_reloads,
                       stats.failed_shader_reloads);
        PLATO_LOG_INFO("Last frame: {} draws, {} triangles; {} meshes, {} bytes uploaded",
                       stats.draws, stats.triangles, stats.meshes, stats.uploaded_bytes);
        if (app.stress()) {
            app.stress()->report();
        }
        if (renderer->device().validation_enabled()) {
            PLATO_LOG_INFO("Validation: {} errors, {} warnings", counts.errors, counts.warnings);
            ok = ok && counts.errors == 0;
        }
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
