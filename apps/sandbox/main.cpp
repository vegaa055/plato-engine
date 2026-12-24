// Sandbox: the interactive test-bed.
//
// A small scene simulated at a fixed 60 Hz, loaded from a world file as entities,
// components and systems (scene.hpp): a cube spinning at the origin carrying three moons (a
// transform hierarchy), a field of generated low-poly asteroids, a 2 km moon 20 km away (reverse-Z
// keeps depth precise out there), and a tiny Newtonian "ship" (no friction: it keeps drifting)
// steered by input actions. Every mesh is generated from a shape asset (assets/sandbox/meshes)
// and drawn with a material (assets/sandbox/materials: lambert, blinn-phong, PBR, glowing). A
// free-fly camera looks at it all over a procedural sky; the deep-space colour leans toward the
// ship's direction of travel. A stats panel (Dear ImGui; F1 hides it) shows frame and GPU times per
// pass, GPU memory, the renderer's counters, the simulation and the camera. The inspector (F2)
// edits any entity's components and any loaded definition, live; "save over the scene file" in the
// stats panel writes the world back to assets/sandbox/scene.world.json. F3 switches debug
// drawing: a grid, the ship's velocity and acceleration, trails, bounds and axes, and an
// outline around the inspector's selection. It demonstrates the
// main-loop pattern, through the system phases:
//   - Input: held inputs (thrust) are sampled once per frame into a component, and
//     one-off presses (boost, reset) become events the next tick reads once;
//   - Sim and PostSim run once per tick; Extract interpolates between the last two
//     ticks with alpha; Render draws;
//   - the camera moves in real time, so it still flies while the simulation is paused.
//
// Camera: hold the right mouse button to fly (mouse looks, WASD moves, Q/E down/up,
// Shift faster, wheel changes speed); gamepad right stick looks. F follows the ship.
// Otherwise WASD / left stick thrust the ship. F5 saves the world (a snapshot, to
// saves/quicksave.world.json beside the executable); F9 loads that save; F12 saves a
// screenshot (screenshots/ beside the executable). Left click
// carves the voxel asteroid under the mouse (the screen's centre while flying); middle
// click or G builds on it.
//
//   sandbox                        windowed
//   sandbox --headless             no window: 10 simulated seconds of full thrust,
//                                  as fast as possible, checked against the exact answer
//   sandbox --headless --realtime  same, paced to real time
//   sandbox --ticks N | --frames N stop after N ticks / frames
//   sandbox --world FILE           start from a world file (a save) instead of the
//                                  asset sandbox.scene
//   sandbox --scenario FILE        start from a scenario's world (what simrun runs; it
//                                  may have no ship): sandbox --scenario
//                                  assets/scenarios/sun_earth_moon.scenario.json
//                                  --camera-frame "solar system" --time-scale 262144
//   sandbox --save-world FILE      save the world to FILE on the way out
//   sandbox --probe-csv FILE       write the gravity probes' samples (energy, momentum,
//                                  their drift) to FILE on the way out
//   sandbox --time-scale X         start at X simulated seconds per real second ([ and ]
//                                  change it)
//   sandbox --no-parallel          run every system on the main thread (the results
//                                  are the same: a check of the parallel schedule)
//   sandbox --threads N            N worker threads (default: one per hardware thread,
//                                  less one)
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
//   --voxel-stress                           carve and build on the voxel body nearest
//                                            the camera
//                                            every few frames, aiming from the camera,
//                                            to test edits, meshing and uploads
//   --switch-stress                          turn rays on and off, and draw voxel bodies from
//                                            meshes and octrees in turn, every few frames
//   --screenshot FILE                        save a frame as a PNG: near the end of a
//                                            --frames N run, else at frame 120 (F12
//                                            saves one any time, to screenshots/)
//   --no-hot-reload                          don't watch shader sources or assets
//   --cooked-only                            load imported meshes from bin/cooked as
//                                            they are, as a shipped program would:
//                                            never cook a stale or missing one
//   --no-ui                                  no debug UI
//   --inspector                              open the inspector (F2) at start, on the ship
//   --diagnostics                            open the Diagnostics window (F4) at start
//   --camera-frame NAME                      start the camera in the reference frame
//                                            named NAME (e.g. "far station"), near its
//                                            origin
//   --over LAT,LON,ALT[,HEADING[,PITCH]]     start the camera ALT metres above the ground
//                                            there (degrees), of the planet with terrain
//                                            nearest to it, looking along HEADING (0 north,
//                                            90 east), PITCH degrees up
//   --date UTC|now                           start a scenario of the real sky on this date
//                                            (2026-12-22T18:00:00Z)
//   --tour [NAME]                            fly the camera along a sandbox.Tour (J starts
//                                            one any time): the scenarios are the tour's.
//                                            Default: from a cockpit to the galaxies
//   --tour-from S                            start S seconds into it
//   --tour-record DIR,COUNT,STEP[,TICKS]     hold the world still and save COUNT frames, the
//                                            tour STEP seconds and the world TICKS ticks
//                                            further on in each, and quit
//   --eye X,Y,Z,TOX,TOY,TOZ                  start the camera at a place in its frame
//                                            (--camera-frame), looking at another; metres
//   --no-debug-draw                          start with debug drawing off (F3)
//   --near M                                 nothing nearer than this is drawn, metres
//   --no-bloom                               no light spreads around what is bright: for
//                                            comparing pictures by the pixel
//   --no-culling                             the GPU draws all of every mesh, seen or not: the
//                                            picture is to be the same
//   --no-lods                                every mesh in full detail, however far off
//   --rays shadows|reflections|all           find those by tracing rays, if the GPU can
//   --no-ray-query                           as on a GPU that traces no rays
//   --voxels meshes|octrees                  what voxel bodies are drawn from
//   --no-effects                             without air, rings, nebulae, plumes and eclipses
//   --show-levels                            tint each level of a planet's terrain
//   --pilot NAME                             fly the craft named NAME (as Tab does) with
//                                            the camera following it
//
// Shader hot reload: while the sandbox runs, edit engine/render/shaders/*.slang and save;
// the scene updates within a second. A compile error is logged and the previous
// shader kept.
//
// Asset hot reload: the same for assets/ (the source folder, found through
// <bin>/assets.source). Edit assets/sandbox/ship.def.json, say max_thrust, and the ship
// flies differently; edit assets/sandbox/scene.world.json and the scene is rebuilt from
// it. An error is logged and the previous values, or scene, kept. Imported meshes too:
// edit assets/sandbox/models/station.glb (or its .mesh.json) and it is cooked again and
// swapped in.
//
// Profiling: build with the relwithdebinfo preset (Tracy) and connect the Tracy
// profiler; capture a frame in RenderDoc to see each pass as a labelled region.
//
// A windowed run exits with a failure code if the validation layer reported errors.

#include <plato/assets/asset_registry.hpp>
#include <plato/astro/ephemeris_components.hpp>
#include <plato/astro/time_scales.hpp>
#include <plato/core/file.hpp>
#include <plato/core/jobs.hpp>
#include <plato/core/log.hpp>
#include <plato/core/math.hpp>
#include <plato/core/random.hpp>
#include <plato/core/units.hpp>
#include <plato/core/version.hpp>
#include <plato/ecs/schedule.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/geometry/shape.hpp>
#include <plato/physics/bodies.hpp>
#include <plato/platform/actions.hpp>
#include <plato/platform/os.hpp>
#include <plato/platform/platform.hpp>
#include <plato/platform/window.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/render/renderer.hpp>
#include <plato/runtime/main_loop.hpp>
#include <plato/sim/particles.hpp>
#include <plato/ui/debug_ui.hpp>
#include <plato/ui/inspector.hpp>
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

#include "damage.hpp"
#include "diagnostics.hpp"
#include "orbit_lab.hpp"
#include "orbits.hpp"
#include "particles.hpp"
#include "scene.hpp"
#include "screenshot.hpp"
#include "terrain.hpp"
#include "tour.hpp"
#include "voxels.hpp"
#include <imgui.h>

namespace {

using namespace plato;
using namespace plato::literals;
using namespace sandbox;

// --- Command line ----------------------------------------------------------------

#if defined(NDEBUG)
constexpr bool validation_by_default = false;
#else
constexpr bool validation_by_default = true;
#endif

/// A place over a planet's ground, and which way to look from it: degrees and metres.
struct OverGround {
    f64 latitude = 0.0;
    f64 longitude = 0.0;
    f64 altitude = 0.0;
    f64 heading = 0.0; ///< from north, eastwards
    f64 pitch = 0.0;   ///< up
};

/// A place in the camera's frame, and what to look at from it: metres.
struct EyeAt {
    dvec3 position{0.0};
    dvec3 target{0.0};
};

/// --tour-record: pictures of a tour, taken with the world held still.
struct TourRecord {
    std::filesystem::path folder;
    u64 count = 0;
    f64 step = 0.0; ///< s of the tour from one to the next
    u64 ticks = 0;  ///< and of the world
};

constexpr std::string_view default_tour = "sandbox.tours.cockpit_to_galaxy";

struct Options {
    bool headless = false;
    bool realtime = false;
    u64 ticks = 0;
    u64 frames = 0;
    bool validation = validation_by_default;
    bool sync_validation = true;
    bool ray_query = true;
    bool vsync = true;
    u32 frames_in_flight = 2;
    bool resize_stress = false;
    bool voxel_stress = false;
    bool switch_stress = false;
    std::string screenshot; ///< save a frame there (with --frames N, near the end)
    bool hot_reload = true;
    bool cooked_only = false; ///< load cooked meshes as they are; never cook
    bool ui = true;
    bool inspector = false;         ///< open the inspector at start
    bool diagnostics = false;       ///< open the Diagnostics window at start
    std::string camera_frame;       ///< start the camera in this frame (by name)
    std::string pilot;              ///< fly this craft at start, followed (by name)
    std::optional<OverGround> over; ///< start the camera there
    std::optional<f64> date;        ///< TDB seconds from J2000
    std::string tour;               ///< a sandbox.Tour to fly, by name
    f64 tour_from = 0.0;            ///< s into it
    std::optional<TourRecord> tour_record;
    std::optional<EyeAt> eye;      ///< start the camera there, in its frame
    std::optional<f64> near_plane; ///< metres
    bool debug_draw = true;
    bool bloom = true;
    bool culling = true;
    bool lods = true;
    render::Rays rays;
    bool octrees = false; ///< voxel bodies are drawn from octrees
    bool effects = true;
    bool show_levels = false; ///< tint each level of terrain
    std::string gpu;
    std::string world;      ///< a world file to start from, instead of sandbox.scene
    std::string scenario;   ///< a scenario, whose world to start from
    std::string save_world; ///< where to save the world at exit
    std::string probe_csv;  ///< where to write the gravity probes' samples at exit
    f64 time_scale = 1.0;
    bool parallel = true; ///< run non-conflicting systems at once
    u32 threads = 0;      ///< worker threads; 0: the hardware's, less one
};

std::optional<u64> parse_count(std::string_view text) {
    u64 value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() || value == 0) {
        return std::nullopt;
    }
    return value;
}

/// What [ and ] go through: doubling up to 16, then by fours to about a million.
constexpr f64 slowest_scale = 1.0 / 16.0;
constexpr f64 fastest_scale = 1'048'576.0;

f64 next_time_scale(f64 scale, bool faster) {
    const f64 factor = (faster ? scale >= 16.0 : scale > 16.0) ? 4.0 : 2.0;
    return std::clamp(faster ? scale * factor : scale / factor, slowest_scale, fastest_scale);
}

std::optional<f64> parse_time_scale(std::string_view text) {
    f64 value = 0.0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size() ||
        !(value >= slowest_scale && value <= fastest_scale)) {
        return std::nullopt;
    }
    return value;
}

/// Up to N numbers with commas between them, and how many there are; none if it is
/// anything else.
template <usize N>
std::optional<std::pair<std::array<f64, N>, usize>> parse_numbers(std::string_view text) {
    std::array<f64, N> values{};
    usize count = 0;
    const char* at = text.data();
    const char* const end = at + text.size();
    while (count < N) {
        const auto [next, error] = std::from_chars(at, end, values[count]);
        if (error != std::errc{} || !std::isfinite(values[count])) {
            return std::nullopt;
        }
        ++count;
        at = next;
        if (at == end) {
            return std::pair(values, count);
        }
        if (*at++ != ',') {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

/// "LAT,LON,ALT[,HEADING[,PITCH]]".
std::optional<OverGround> parse_over(std::string_view text) {
    const auto numbers = parse_numbers<5>(text);
    if (!numbers || numbers->second < 3 || std::abs(numbers->first[0]) > 90.0 ||
        !(numbers->first[2] >= 0.0)) {
        return std::nullopt;
    }
    const std::array<f64, 5>& values = numbers->first;
    return OverGround{.latitude = values[0],
                      .longitude = values[1],
                      .altitude = values[2],
                      .heading = values[3],
                      .pitch = values[4]};
}

/// "X,Y,Z,TOX,TOY,TOZ".
std::optional<EyeAt> parse_eye(std::string_view text) {
    const auto numbers = parse_numbers<6>(text);
    if (!numbers || numbers->second != 6) {
        return std::nullopt;
    }
    const std::array<f64, 6>& v = numbers->first;
    return EyeAt{.position = dvec3(v[0], v[1], v[2]), .target = dvec3(v[3], v[4], v[5])};
}

/// "DIR,COUNT,STEP[,TICKS]".
std::optional<TourRecord> parse_record(std::string_view text) {
    const usize folder = text.find(',');
    if (folder == std::string_view::npos || folder == 0) {
        return std::nullopt;
    }
    const auto numbers = parse_numbers<3>(text.substr(folder + 1));
    if (!numbers || numbers->second < 2) {
        return std::nullopt;
    }
    const auto [count, step, ticks] = numbers->first;
    if (!(count >= 1.0 && count <= 1000.0) || !(step >= 0.0) || !(ticks >= 0.0 && ticks <= 1e6)) {
        return std::nullopt;
    }
    return TourRecord{.folder = std::filesystem::path(text.substr(0, folder)),
                      .count = static_cast<u64>(count),
                      .step = step,
                      .ticks = static_cast<u64>(ticks)};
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
        } else if (arg == "--no-ray-query") {
            options.ray_query = false;
        } else if (arg == "--no-vsync") {
            options.vsync = false;
        } else if (arg == "--gpu" && has_value) {
            options.gpu = args[++i];
        } else if (arg == "--world" && has_value) {
            options.world = args[++i];
        } else if (arg == "--scenario" && has_value) {
            options.scenario = args[++i];
        } else if (arg == "--save-world" && has_value) {
            options.save_world = args[++i];
        } else if (arg == "--probe-csv" && has_value) {
            options.probe_csv = args[++i];
        } else if (arg == "--resize-stress") {
            options.resize_stress = true;
        } else if (arg == "--voxel-stress") {
            options.voxel_stress = true;
        } else if (arg == "--switch-stress") {
            options.switch_stress = true;
        } else if (arg == "--screenshot" && has_value) {
            options.screenshot = args[++i];
        } else if (arg == "--no-hot-reload") {
            options.hot_reload = false;
        } else if (arg == "--cooked-only") {
            options.cooked_only = true;
        } else if (arg == "--no-ui") {
            options.ui = false;
        } else if (arg == "--inspector") {
            options.inspector = true;
        } else if (arg == "--diagnostics") {
            options.diagnostics = true;
        } else if (arg == "--show-levels") {
            options.show_levels = true;
        } else if (arg == "--no-bloom") {
            options.bloom = false;
        } else if (arg == "--no-culling") {
            options.culling = false;
        } else if (arg == "--no-lods") {
            options.lods = false;
        } else if (arg == "--rays" && has_value) {
            const std::string_view what = args[++i];
            options.rays.shadows = what == "shadows" || what == "all";
            options.rays.reflections = what == "reflections" || what == "all";
            if (!options.rays.any()) {
                PLATO_LOG_WARN("--rays {}: neither shadows, reflections nor all", what);
            }
        } else if (arg == "--voxels" && has_value) {
            const std::string_view what = args[++i];
            options.octrees = what == "octrees";
            if (!options.octrees && what != "meshes") {
                PLATO_LOG_WARN("--voxels {}: neither meshes nor octrees", what);
            }
        } else if (arg == "--no-effects") {
            options.effects = false;
        } else if (arg == "--no-debug-draw") {
            options.debug_draw = false;
        } else if (arg == "--date" && has_value) {
            const std::string_view text(args[++i]);
            if (text == "now") {
                options.date = astro::tdb_now();
            } else if (const auto date = astro::parse_utc(text)) {
                options.date = astro::tdb_of(*date);
            } else {
                PLATO_LOG_WARN("Ignoring --date: {}", date.error().message);
            }
        } else if (arg == "--tour") {
            options.tour = has_value && !std::string_view(args[i + 1]).starts_with("--")
                               ? std::string(args[++i])
                               : std::string(default_tour);
        } else if (arg == "--tour-from" && has_value) {
            const auto seconds = parse_numbers<1>(args[++i]);
            if (seconds && seconds->first[0] >= 0.0) {
                options.tour_from = seconds->first[0];
            } else {
                PLATO_LOG_WARN("Ignoring invalid --tour-from value '{}' (seconds)", args[i]);
            }
        } else if (arg == "--tour-record" && has_value) {
            const std::string_view text(args[++i]);
            options.tour_record = parse_record(text);
            if (!options.tour_record) {
                PLATO_LOG_WARN("Ignoring invalid --tour-record value '{}' (DIR,COUNT,STEP[,TICKS])",
                               text);
            }
        } else if (arg == "--eye" && has_value) {
            const std::string_view text(args[++i]);
            options.eye = parse_eye(text);
            if (!options.eye) {
                PLATO_LOG_WARN("Ignoring invalid --eye value '{}' (X,Y,Z,TOX,TOY,TOZ)", text);
            }
        } else if (arg == "--near" && has_value) {
            const std::string_view text(args[++i]);
            f64 metres = 0.0;
            const auto [end, error] =
                std::from_chars(text.data(), text.data() + text.size(), metres);
            if (error == std::errc{} && end == text.data() + text.size() && metres >= 1e-6 &&
                metres <= 1e6) {
                options.near_plane = metres;
            } else {
                PLATO_LOG_WARN("Ignoring invalid --near value '{}' (1e-6 to 1e6 metres)", text);
            }
        } else if (arg == "--over" && has_value) {
            const std::string_view text(args[++i]);
            options.over = parse_over(text);
            if (!options.over) {
                PLATO_LOG_WARN("Ignoring invalid --over value '{}' (LAT,LON,ALT[,HEADING[,PITCH]])",
                               text);
            }
        } else if (arg == "--pilot" && has_value) {
            options.pilot = args[++i];
        } else if (arg == "--camera-frame" && has_value) {
            options.camera_frame = args[++i];
        } else if (arg == "--time-scale" && has_value) {
            const std::string_view text(args[++i]);
            if (const auto scale = parse_time_scale(text)) {
                options.time_scale = *scale;
            } else {
                PLATO_LOG_WARN("Ignoring invalid --time-scale value '{}' ({} to {})", text,
                               slowest_scale, fastest_scale);
            }
        } else if (arg == "--no-parallel") {
            options.parallel = false;
        } else if (arg == "--threads" && has_value) {
            const std::string_view text(args[++i]);
            if (const auto count = parse_count(text); count && *count <= 256) {
                options.threads = static_cast<u32>(*count);
            } else {
                PLATO_LOG_WARN("Ignoring invalid --threads value '{}' (1-256)", text);
            }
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

/// The slowest and fastest the wheel makes the camera fly, m/s.
constexpr f64 slowest_flight = 1e-3;
constexpr f64 fastest_flight = 1e8;

constexpr ActionId quit_action = "app.quit"_action;
constexpr ActionId pause_action = "sim.pause"_action;
constexpr ActionId step_action = "sim.step"_action;
constexpr ActionId faster_action = "sim.faster"_action;
constexpr ActionId slower_action = "sim.slower"_action;
constexpr ActionId normal_speed_action = "sim.normal_speed"_action;
constexpr ActionId vsync_action = "render.vsync"_action;
constexpr ActionId stats_action = "ui.stats"_action;
constexpr ActionId inspector_action = "ui.inspector"_action;
constexpr ActionId diagnostics_action = "ui.diagnostics"_action;
constexpr ActionId debug_draw_action = "ui.debug_draw"_action;
constexpr ActionId voxel_carve_action = "voxel.carve"_action;
constexpr ActionId voxel_build_action = "voxel.build"_action;
constexpr ActionId save_action = "world.save"_action;
constexpr ActionId screenshot_action = "ui.screenshot"_action;
constexpr ActionId load_action = "world.load"_action;
constexpr ActionId fly_action = "camera.fly"_action;
constexpr ActionId follow_action = "camera.follow"_action;
constexpr ActionId tour_action = "camera.tour"_action;
constexpr ActionId pilot_action = "craft.pilot"_action;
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
    actions.bind("sim.normal_speed", KeyBinding{.key = Key::Backslash});
    actions.bind("render.vsync", KeyBinding{.key = Key::V});
    actions.bind("ui.stats", KeyBinding{.key = Key::F1});
    actions.bind("ui.debug_draw", KeyBinding{.key = Key::F3});
    actions.bind("voxel.carve", MouseButtonBinding{.button = MouseButton::Left});
    actions.bind("voxel.build", MouseButtonBinding{.button = MouseButton::Middle});
    actions.bind("voxel.build", KeyBinding{.key = Key::G});
    actions.bind("ui.inspector", KeyBinding{.key = Key::F2});
    actions.bind("ui.diagnostics", KeyBinding{.key = Key::F4});
    actions.bind("world.save", KeyBinding{.key = Key::F5});
    actions.bind("ui.screenshot", KeyBinding{.key = Key::F12});
    actions.bind("world.load", KeyBinding{.key = Key::F9});
    actions.bind("ship.reset", KeyBinding{.key = Key::R});
    actions.bind("ship.boost", KeyBinding{.key = Key::Space});
    actions.bind("ship.boost", GamepadButtonBinding{.button = GamepadButton::South});
    actions.bind("ship.thrust_x", KeyAxisBinding{.negative = Key::A, .positive = Key::D});
    actions.bind("ship.thrust_x", GamepadAxisBinding{.axis = GamepadAxis::LeftX});
    actions.bind("ship.thrust_y", KeyAxisBinding{.negative = Key::S, .positive = Key::W});
    // SDL reports stick-up as negative Y; flip it so "forward" is positive.
    actions.bind("ship.thrust_y", GamepadAxisBinding{.axis = GamepadAxis::LeftY, .scale = -1.0F});

    // A craft: Tab takes its controls (and gives them back to the ship).
    actions.bind("craft.pilot", KeyBinding{.key = Key::Tab});
    actions.bind("craft.translate_x", KeyAxisBinding{.negative = Key::A, .positive = Key::D});
    actions.bind("craft.translate_y",
                 KeyAxisBinding{.negative = Key::LeftCtrl, .positive = Key::Space});
    actions.bind("craft.translate_z", KeyAxisBinding{.negative = Key::S, .positive = Key::W});
    actions.bind("craft.pitch", KeyAxisBinding{.negative = Key::Down, .positive = Key::Up});
    actions.bind("craft.yaw", KeyAxisBinding{.negative = Key::Right, .positive = Key::Left});
    actions.bind("craft.roll", KeyAxisBinding{.negative = Key::E, .positive = Key::Q});
    actions.bind("craft.hold_velocity", KeyBinding{.key = Key::T});
    actions.bind("craft.undock", KeyBinding{.key = Key::U});

    // Camera. WASD drive the ship unless the right mouse button is held.
    actions.bind("camera.fly", MouseButtonBinding{.button = MouseButton::Right});
    actions.bind("camera.follow", KeyBinding{.key = Key::F});
    actions.bind("camera.tour", KeyBinding{.key = Key::J});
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
        const u64 k = frame / frames_per_step;
        if (frame % frames_per_step != 0) {
            // Before vsync changes, every frame, as when an edge is dragged: swapchains that
            // were replaced then are still there when it does.
            if (toggles_vsync(k + 1) && !window.minimized()) {
                window.set_size(sizes[frame % sizes.size()]);
                ++resizes_;
            }
            return;
        }
        if (window.minimized()) {
            window.restore();
            ++restores_;
        } else if (k % 8 == 7) {
            window.minimize();
            ++minimizes_;
        } else if (toggles_vsync(k)) {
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
    static constexpr bool toggles_vsync(u64 step) { return step % 13 == 6 && step % 8 != 7; }
    static constexpr std::array sizes{ivec2(1280, 720), ivec2(640, 360),  ivec2(1600, 900),
                                      ivec2(320, 200),  ivec2(1024, 768), ivec2(800, 800),
                                      ivec2(1920, 400), ivec2(400, 1000)};
    u32 resizes_ = 0;
    u32 minimizes_ = 0;
    u32 restores_ = 0;
    u32 vsync_toggles_ = 0;
};

// --- The app -------------------------------------------------------------------------

/// Radians per pixel of mouse motion, and per second at full stick.
constexpr f32 mouse_look_rate = 0.0025F;
constexpr f32 stick_look_rate = 2.5F;

/// The ship's state, for the headless check.
struct ShipState {
    dvec3 position{0.0};
    dvec3 velocity{0.0};
};

class SandboxApp final : public Application {
public:
    /// `world`: set up by init_world() and loaded from `scene`, its ship `ship`.
    SandboxApp(Window* window, render::Renderer* renderer, ui::DebugUi* debug_ui,
               const reflect::TypeRegistry* types, ecs::World world, ecs::Entity ship,
               assets::AssetHandle<ecs::WorldDef> scene, bool scripted,
               std::optional<ResizeStress> stress, JobSystem* parallel_jobs)
        : window_(window)
        , renderer_(renderer)
        , ui_(debug_ui)
        , types_(types)
        , scripted_(scripted)
        , stress_(stress)
        , world_(std::move(world))
        , ship_(ship)
        , scene_(std::move(scene))
        , scene_version_(scene_.version())
        , save_path_(executable_directory() / "saves" / "quicksave.world.json") {
        camera_.position = dvec3(0.0, 2.0, 20.0);
        controller_.look_at(camera_, dvec3(0.0, -1.0, 0.0));
        add_scene_systems(schedule_, scripted, renderer != nullptr);
        schedule_.set_jobs(parallel_jobs);
    }

    void update(const Frame& frame) override {
        // Finished loads and hot reloads land here, between frames.
        static_cast<void>(services().assets->update());
        if (renderer_ != nullptr) {
            refresh_render_library(world_.resources().get<RenderLibrary>(), *renderer_);
        }
        if (scene_.version() != scene_version_) {
            scene_version_ = scene_.version();
            replace_scene(*scene_, std::format("Scene {} reloaded", scene_.name()), frame.loop);
        }
        if (scripted_) {
            schedule_.run(ecs::Phase::Input, world_, context(frame));
            limit_warp(frame.loop.clock());
            return;
        }

        // Input the debug UI is using is not the game's. While the mouse flies the
        // camera, the UI ignores it instead.
        InputState input = frame.input;
        bool ui_has_mouse = false;
        if (ui_ != nullptr) {
            const bool flying = window_ != nullptr && window_->relative_mouse_mode();
            ui_->set_mouse_enabled(!flying);
            if (ui_->wants_keyboard()) {
                input.hide_keyboard();
            }
            if (!flying && ui_->wants_mouse()) {
                input.hide_mouse();
                ui_has_mouse = true;
            }
        }
        actions().update(input);
        FixedStepClock& clock = frame.loop.clock();
        if (actions().pressed(stats_action)) {
            show_stats_ = !show_stats_;
        }
        if (actions().pressed(inspector_action)) {
            show_inspector_ = !show_inspector_;
        }
        if (actions().pressed(diagnostics_action)) {
            show_diagnostics_ = !show_diagnostics_;
        }
        if (actions().pressed(debug_draw_action)) {
            DebugView& view = world_.resources().get<DebugView>();
            view.enabled = !view.enabled;
            PLATO_LOG_INFO("Debug drawing {}", view.enabled ? "on" : "off");
        }
        if (actions().pressed(save_action)) {
            quick_save(clock.sim_time());
        }
        if (actions().pressed(screenshot_action)) {
            screenshot(executable_directory() / "screenshots" /
                       std::format("shot-{}.png", ++shots_taken_));
        }
        if (screenshot_frame_ != 0 && frame.index == screenshot_frame_) {
            screenshot(screenshot_path_);
        }
        if (actions().pressed(load_action)) {
            quick_load(frame);
        }

        if (actions().pressed(quit_action)) {
            frame.loop.request_quit();
        }
        if (actions().pressed(pause_action)) {
            clock.set_paused(!clock.paused());
            PLATO_LOG_INFO("Simulation {}", clock.paused() ? "paused" : "resumed");
        }
        if (actions().pressed(step_action) && clock.paused()) {
            clock.step_once();
        }
        if (renderer_ != nullptr && actions().pressed(vsync_action)) {
            renderer_->set_vsync(!renderer_->vsync());
            PLATO_LOG_INFO("Vsync {}", renderer_->vsync() ? "on" : "off");
        }
        if (stress_ && window_ != nullptr && renderer_ != nullptr) {
            stress_->step(*window_, *renderer_, frame.index);
        }
        if (actions().pressed(faster_action) || actions().pressed(slower_action)) {
            clock.set_time_scale(
                next_time_scale(clock.time_scale(), actions().pressed(faster_action)));
            PLATO_LOG_INFO("Time scale x{}", clock.time_scale());
        }
        if (actions().pressed(normal_speed_action)) {
            clock.set_time_scale(1.0);
            PLATO_LOG_INFO("Time scale x1");
        }

        if (actions().pressed(pilot_action)) {
            toggle_pilot();
        }
        world_.resources().get<InputFocus>().camera_flying = update_camera(frame.real_dt);
        if (actions().pressed(tour_action)) {
            start_tour(tour_name_, 0.0, frame.loop);
        }
        update_tour(frame);
        place_viewpoint();
        update_voxel_cursor(input, ui_has_mouse, frame.index);
        schedule_.run(ecs::Phase::Input, world_, context(frame));
        limit_warp(clock);
    }

    void simulate(const Tick& tick) override {
        const ecs::SystemContext tick_context{
            .dt = tick.dt, .normal_dt = tick.normal_dt, .time = tick.time, .tick = tick.index};
        schedule_.run(ecs::Phase::Sim, world_, tick_context);
        schedule_.run(ecs::Phase::PostSim, world_, tick_context);
    }

    void render(const Frame& frame) override {
        // Interpolated between the last two ticks for smooth display at any frame rate.
        const ShipState ship = state();
        const dvec3 shown = // in the followed entity's frame
            world_.alive(followed())
                ? ecs::interpolated_world_transform(world_.registry(), followed(), frame.alpha)
                      .position
                : dvec3(0.0);
        ship_shown_ = shown;

        if (renderer_ != nullptr) {
            // Everything is drawn in the camera's frame (ADR 0019): the frames as they
            // are shown this frame, and the camera moved into whichever it has reached.
            RenderFrame& render_frame = world_.resources().get<RenderFrame>();
            render_frame.frames = sim::Frames::build(world_.registry(), frame.alpha);
            if (tour_) {
                follow_tour(render_frame.frames);
            } else {
                update_camera_frame(render_frame.frames);
            }
            render_frame.frame = camera_frame_;
            if (!tour_) {
                meet_the_ground(frame.alpha);
            }

            render::Camera view_camera = camera_;
            if (follow_) {
                view_camera.position += shown; // the camera's position is relative to the ship
            }
            DrawRequest& request = world_.resources().get<DrawRequest>();
            request.renderer = renderer_;
            request.camera = view_camera;
            request.fade = tour_ ? tour_->fade() : 0.0F;
            request.seconds = static_cast<f32>(frame.real_dt);
            if (window_ != nullptr) {
                const ivec2 pixels = window_->size_in_pixels();
                if (pixels.x > 0 && pixels.y > 0) {
                    request.aspect = static_cast<f32>(pixels.x) / static_cast<f32>(pixels.y);
                    request.lines = pixels.y;
                }
            }
            const ecs::SystemContext frame_context = context(frame);
            schedule_.run(ecs::Phase::Extract, world_, frame_context);
            outline_selection(frame.alpha);

            render::Overlay* overlay = nullptr;
            if (ui_ != nullptr) {
                ui_->begin_frame();
                build_ui(frame, shown);
                caption_ui(frame);
                ui_->end_frame();
                overlay = ui_->overlay();
            }
            request.overlay = overlay;
            // The sky and the sun are fixed to the world's axes; a turned or turning
            // camera frame (a planet's surface) sees them turn.
            const sim::FrameTree& tree = render_frame.frames.tree();
            request.sky_orientation = tree.orientation(
                dquat(1.0, 0.0, 0.0, 0.0), render_frame.frames.id(camera_frame_), sim::root_frame);
            request.lighting.sun_direction = vec3(glm::conjugate(request.sky_orientation) *
                                                  dvec3(request.lighting.sun_direction));
            // The Environment system set the sky this frame; tint it by the ship's speed.
            request.sky.background_color = space_color(request.sky.background_color, ship.velocity);
            if (!bloom_) {
                request.film.bloom.strength = 0.0F;
            }
            schedule_.run(ecs::Phase::Render, world_, frame_context);
            save_capture(); // a screenshot asked for a frame or two ago

            frame_history_.push(static_cast<f32>(frame.real_dt * 1000.0));
            gpu_history_.push(static_cast<f32>(renderer_->stats().gpu_frame_ms));
            if (request.error) {
                PLATO_LOG_FATAL("Rendering failed: {}", *request.error);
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
            clock.paused() ? " [paused]" : std::format(" x{:.4g}", clock.running_scale());
        const dvec3 eye = follow_ ? camera_.position + shown : camera_.position;
        const std::string ship_text =
            has_ship() ? std::format(" | ship ({:+.1f}, {:+.1f}) m, ({:+.1f}, {:+.1f}) m/s",
                                     shown.x, shown.y, ship.velocity.x, ship.velocity.y)
                       : std::string();
        window_->set_title(
            std::format("Plato sandbox | {}{}{} | camera ({:+.4g}, {:+.4g}, {:+.4g}) "
                        "in {} {:.4g} m/s{} | {:.0f} fps",
                        time_text(clock.sim_time()), status, ship_text, eye.x, eye.y, eye.z,
                        camera_frame_name(), controller_.speed, follow_ ? " following" : "",
                        stats.frames_per_second));
    }

    /// The simulated time as people read it: the date, in a world that has one.
    [[nodiscard]] std::string time_text(f64 time) const {
        if (const auto epoch = astro::epoch_of(world_); epoch && *epoch) {
            return astro::format_utc(astro::utc_of(**epoch + time));
        }
        return std::format("t {:.2f} s ({:.2f} days)", time, time / 86'400.0);
    }

    /// Whether the scene has a ship (a scenario may not).
    [[nodiscard]] bool has_ship() const { return world_.alive(ship_); }
    /// The ship at the latest tick; zero without one.
    [[nodiscard]] ShipState state() const {
        if (!has_ship()) {
            return {};
        }
        const ecs::Registry& registry = world_.registry();
        return {.position = registry.get<ecs::Transform>(ship_).position,
                .velocity = registry.get<Velocity>(ship_).linear};
    }
    /// The whole world, as a world file.
    /// Saves the world as a world file with the asset ID `id`.
    Result<> save_world_to(const std::filesystem::path& path, f64 time,
                           const std::string& id = "sandbox.quicksave") {
        if (world_.alive(viewpoint_)) {
            world_.destroy(viewpoint_); // the camera's: not part of the world (placed again)
        }
        auto saved = ecs::save_world(world_, *services().components).and_then([&](auto def) {
            def.time = time;
            return reflect::to_json(*types_, def, {{"$id", id}});
        });
        if (!saved) {
            return std::unexpected(std::move(saved.error()));
        }
        if (path.has_parent_path()) {
            std::error_code ignored;
            std::filesystem::create_directories(path.parent_path(), ignored);
        }
        if (auto written = files::write_text(path, *saved); !written) {
            return written;
        }
        PLATO_LOG_INFO("Saved {} entities to {} ({} bytes)", world_.size(), path.string(),
                       saved->size());
        return {};
    }
    /// Writes every gravity probe's samples as CSV (--probe-csv).
    Result<> write_probes_to(const std::filesystem::path& path) const {
        return write_probe_csv(world_, path);
    }
    [[nodiscard]] bool render_failed() const noexcept { return render_failed_; }
    void open_diagnostics() noexcept { show_diagnostics_ = true; }
    /// Opens the inspector on the ship.
    /// Carve and build on the voxel body nearest the camera every few frames
    /// (--voxel-stress).
    void set_voxel_stress(bool on) noexcept { voxel_stress_ = on; }
    /// Turn rays and octrees on and off all the time (--switch-stress).
    void set_switch_stress(bool on) noexcept { switch_stress_ = on; }
    /// Save frame `frame` to `path` (--screenshot).
    void schedule_screenshot(std::filesystem::path path, u64 frame) {
        screenshot_path_ = std::move(path);
        screenshot_frame_ = frame;
    }
    /// Whether a screenshot was asked for and never written.
    [[nodiscard]] bool screenshot_pending() const noexcept { return !capture_path_.empty(); }
    void report_particles() const {
        const auto* gpu = world_.resources().find<ParticleClouds>();
        if (gpu != nullptr && gpu->solver && gpu->solver->stats().submissions > 0) {
            const particles::SolverStats stats = gpu->solver->stats();
            u32 drawn = 0;
            f64 draw_ms = 0.0;
            if (renderer_ != nullptr) {
                const render::RendererStats drawing = renderer_->stats();
                drawn = drawing.particles;
                for (const rhi::GpuTiming& zone : drawing.gpu_zones) {
                    draw_ms += zone.name == "Particles" ? zone.milliseconds : 0.0;
                }
            }
            PLATO_LOG_INFO("Particles: {} drawn in the last frame in {:.2f} ms of GPU; {} steps "
                           "in {} submissions, {:.2f} ms each lately",
                           drawn, draw_ms, stats.steps, stats.submissions, stats.step_ms);
        }
    }

    void report_terrain() const {
        const auto& terrain = world_.resources().get<TerrainRendering>();
        if (terrain.planets.empty() || renderer_ == nullptr) {
            return;
        }
        const render::RendererStats stats = renderer_->stats();
        f64 draw_ms = 0.0;
        for (const rhi::GpuTiming& zone : stats.gpu_zones) {
            draw_ms += zone.name == "Terrain" ? zone.milliseconds : 0.0;
        }
        PLATO_LOG_INFO(
            "Terrain: {} patches ({} triangles) in the last frame in {:.2f} ms of GPU, "
            "chosen in {:.2f} ms; {} alive ({} MB set aside), {} made at {:.2f} ms each",
            stats.terrain_patches, stats.terrain_triangles, draw_ms, terrain.select_ms,
            stats.terrain_patches_alive, stats.terrain_bytes / 1'000'000, terrain.patches_made,
            terrain.patches_made > 0 ? terrain.make_ms / static_cast<f64>(terrain.patches_made)
                                     : 0.0);
        for (const auto& [entity, planet] : terrain.planets) {
            PLATO_LOG_INFO("  {}: {} drawn, down to level {}; {} off screen, {} beyond the "
                           "horizon, {} still wanted",
                           planet.name, planet.shown.size(), planet.deepest, planet.off_screen,
                           planet.beyond_horizon, planet.wanted);
        }
    }
    /// Puts the camera over the ground (--over) as soon as there is some.
    void start_over(const OverGround& over) { start_over_ = over; }
    void set_eye(const EyeAt& eye) {
        camera_.position = eye.position;
        controller_.look_at(camera_, eye.target);
    }
    void hide_debug_drawing() { world_.resources().get<DebugView>().enabled = false; }
    void set_near(f64 metres) { camera_.near = metres; }
    void turn_off_culling() {
        world_.resources().get<DebugView>().culling = {
            .outside = false, .facing_away = false, .hidden = false};
    }
    void turn_off_lods() { world_.resources().get<DebugView>().detail_pixels = 0.0F; }
    void set_rays(const render::Rays& rays) {
        world_.resources().get<DebugView>().rays = rays;
        if (rays.any() && renderer_ != nullptr && !renderer_->traces_rays()) {
            PLATO_LOG_WARN("This GPU traces no rays: shadow maps and the sky are used instead");
        }
    }
    void draw_octrees() { world_.resources().get<VoxelRendering>().octrees = true; }
    void turn_off_effects() { world_.resources().get<DebugView>().effects = false; }
    void show_terrain_levels() { world_.resources().get<DebugView>().terrain_levels = true; }

    [[nodiscard]] const VoxelRendering& voxels() const {
        return world_.resources().get<VoxelRendering>();
    }

    /// Puts the camera in the frame named `name`, near its origin, looking at it.
    /// False if there is no such frame.
    bool start_camera_in(std::string_view name) { return find_and_jump_to(name); }

    /// Flies the craft named `name`, as Tab does, with the camera following it. False if
    /// no craft has that name.
    bool start_piloting(std::string_view name) {
        InputFocus& focus = world_.resources().get<InputFocus>();
        for (const ecs::Entity entity :
             world_.registry().view<physics::Craft, physics::CraftControls>()) {
            const auto* named = world_.registry().try_get<ecs::Name>(entity);
            if (named == nullptr || named->value != name) {
                continue;
            }
            while (focus.piloted != entity) {
                toggle_pilot(); // through the craft in turn, the logging and resets with it
            }
            set_follow(true);
            // Following keeps the camera's distance: from out of sight, come up behind it.
            constexpr f64 in_sight = 200.0; // m
            if (glm::length(camera_.position) > in_sight) {
                const dquat turned =
                    ecs::compute_world_transform(world_.registry(), entity).rotation;
                camera_frame_ = ecs::frame_of(world_.registry(), entity);
                camera_.position = turned * dvec3(5.0, 4.0, 14.0);
                controller_.set_up(camera_, turned * dvec3(0.0, 1.0, 0.0), false);
                controller_.look_at(camera_, dvec3(0.0));
            }
            return true;
        }
        return false;
    }

    /// Flies the camera along the sandbox.Tour named `name`, from `from` seconds into it: its
    /// scenario replaces the scene. False, and nothing changed, if it cannot be loaded.
    bool start_tour(const std::string& name, f64 from, MainLoop& loop) {
        auto def = services().assets->load_now<TourDef>(name);
        if (!def) {
            PLATO_LOG_ERROR("No tour {}: {}", name, def.error());
            return false;
        }
        Tour tour(std::move(*def));
        // Into the stage it is in by then.
        for (bool more = tour.advance(from); more;) {
            more = tour.advance(0.0);
        }
        if (!load_tour_stage(tour, loop)) {
            return false;
        }
        tour_name_ = name;
        tour_ = std::move(tour);
        show_stats_ = false; // F1 brings it back
        PLATO_LOG_INFO("Tour {}: the right mouse button takes the camera over", name);
        return true;
    }
    void turn_off_bloom() { bloom_ = false; }
    void record_tour(TourRecord record) { tour_record_ = std::move(record); }

    void open_inspector() {
        show_inspector_ = true;
        inspector_.select(ship_);
    }
    [[nodiscard]] const std::optional<ResizeStress>& stress() const noexcept { return stress_; }

private:
    [[nodiscard]] ActionMap& actions() { return world_.resources().get<ActionMap>(); }
    [[nodiscard]] SceneServices& services() { return world_.resources().get<SceneServices>(); }

    /// Tells the clock the longest tick that what is running now can take (ADR 0024).
    void limit_warp(FixedStepClock& clock) {
        const auto on = [this](std::string_view system) {
            const ecs::SystemInfo* info = schedule_.find(system);
            return info != nullptr && info->enabled;
        };
        warp_limit_ = {};
        if (on("Gravity")) {
            warp_limit_.tighten(sim::gravity_warp_limit(world_, clock.tick_seconds()));
        }
        if (on("Orbit lab")) {
            warp_limit_.tighten(lab_warp_limit(world_));
        }
        if (on("Rigid bodies")) {
            warp_limit_.tighten(physics::physics_warp_limit(world_, clock.tick_seconds()));
        }
        if (on("Particles")) {
            warp_limit_.tighten(sim::particle_warp_limit(world_));
        }
        // Thrust is integrated one step a tick: no warp while the engine burns.
        for (auto [entity, controls] : world_.registry().view<ShipControls>().each()) {
            if (controls.thrust != dvec3(0.0)) {
                warp_limit_.tighten(
                    {.longest_tick = clock.tick_seconds(), .what = "ship's engine"});
            }
        }
        clock.limit_tick(warp_limit_.longest_tick);
    }

    /// Swaps in a scene, and the time it is at; if it fails, the running one stays.
    /// Returns whether it is in.
    bool replace_scene(const ecs::WorldDef& scene, const std::string& what, MainLoop& loop) {
        auto ship = load_scene(world_, scene);
        if (!ship) {
            if (world_.alive(ship_)) {
                PLATO_LOG_ERROR("{}, but not loaded: {}; the running scene stays", what,
                                ship.error());
                return false;
            }
            // Failed after clearing the world (a prefab changed mid-load): nothing to run.
            PLATO_LOG_FATAL("{}, and the world lost: {}", what, ship.error());
            loop.request_quit();
            return false;
        }
        set_follow(false); // what it followed may be gone, or its id reused
        world_.resources().get<InputFocus>().piloted = ecs::null_entity;
        ship_ = *ship;
        loop.clock().set_sim_time(scene.time);
        inspector_.select(ecs::null_entity); // ids are reused: it would show another entity
        PLATO_LOG_INFO("{}: {} entities", what, world_.size());
        return true;
    }

    /// Writes the world over the scene's own file (the asset sandbox.scene). With hot
    /// reload on, the scene is then rebuilt from it.
    void save_scene(f64 time) {
        const assets::AssetInfo* info = services().assets->find(scene_.id());
        if (info == nullptr) {
            PLATO_LOG_ERROR("Cannot save the scene: {} is no longer indexed", scene_.name());
            return;
        }
        if (auto saved = save_world_to(info->path, time, std::string(scene_.name())); !saved) {
            PLATO_LOG_ERROR("Could not save the scene: {}", saved.error());
        }
    }

    void quick_save(f64 time) {
        if (auto saved = save_world_to(save_path_, time); !saved) {
            PLATO_LOG_ERROR("Quick save failed: {}", saved.error());
        }
    }

    void quick_load(const Frame& frame) {
        auto scene = files::read_text(save_path_).and_then([&](const std::string& text) {
            return reflect::from_json<ecs::WorldDef>(*types_, text);
        });
        if (!scene) {
            PLATO_LOG_ERROR("Quick load failed: {}", scene.error());
            return;
        }
        tour_.reset();
        replace_scene(*scene, std::format("Loaded {}", save_path_.string()), frame.loop);
    }

    /// Ask the renderer for this frame; save_capture() writes it once it is back.
    void screenshot(std::filesystem::path path) {
        if (renderer_ == nullptr) {
            return;
        }
        if (auto requested = renderer_->request_capture(); !requested) {
            PLATO_LOG_ERROR("No screenshot: {}", requested.error());
            return;
        }
        capture_path_ = std::move(path);
    }

    void save_capture() {
        if (renderer_ == nullptr) {
            return;
        }
        std::optional<render::Capture> capture = renderer_->take_capture();
        if (!capture || capture_path_.empty()) {
            return;
        }
        if (auto written = write_png(capture_path_, capture->width, capture->height, capture->rgba);
            !written) {
            PLATO_LOG_ERROR("Screenshot not saved: {}", written.error());
        } else {
            PLATO_LOG_INFO("Screenshot {}x{} saved to {}", capture->width, capture->height,
                           capture_path_.string());
        }
        capture_path_.clear();
    }

    static ecs::SystemContext context(const Frame& frame) {
        const FixedStepClock& clock = frame.loop.clock();
        return {.dt = frame.real_dt,
                .normal_dt = clock.tick_seconds(),
                .time = clock.sim_time(),
                .tick = clock.tick_count(),
                .alpha = frame.alpha};
    }

    /// The stats panel: engine sections from plato::ui, then the sandbox's own.
    void build_ui(const Frame& frame, const dvec3& ship) {
        if (show_demo_) {
            ImGui::ShowDemoWindow(&show_demo_);
        }
        if (show_inspector_) {
            // Between frames' systems: the inspector changes the world directly.
            inspector_.draw({.world = &world_,
                             .components = services().components,
                             .assets = services().assets},
                            &show_inspector_);
        }
        if (show_diagnostics_) {
            diagnostics_window(world_, executable_directory() / "diagnostics", &show_diagnostics_);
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
        ui::world_section(world_, schedule_);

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
            time_warp_ui(clock, loop);
            if (has_ship()) {
                const dvec3 velocity = world_.registry().get<Velocity>(ship_).linear;
                ImGui::Text("ship  (%+.2f, %+.2f) m  (%+.2f, %+.2f) m/s", ship.x, ship.y,
                            velocity.x, velocity.y);
                if (ImGui::Button("reset ship (R)")) {
                    ecs::send_event(world_, ShipCommand::Reset);
                }
            }
            if (const auto* library = world_.resources().find<RenderLibrary>();
                library != nullptr && library->imported > 0) {
                ImGui::Text("meshes: %zu, %zu of them cooked (%zu cooked this run)",
                            library->meshes.size(), library->imported, library->cooked);
            }
            ImGui::Text("world: %zu entities", world_.size());
            ImGui::SameLine();
            if (ImGui::Button("save (F5)")) {
                quick_save(frame.loop.clock().sim_time());
            }
            ImGui::SameLine();
            if (ImGui::Button("load (F9)")) {
                quick_load(frame);
            }
            if (scene_.valid()) {
                if (ImGui::Button("save over the scene file")) {
                    save_scene(frame.loop.clock().sim_time());
                }
                ImGui::SetItemTooltip("Write the world to %s; hot reload then loads it back",
                                      std::string(scene_.name()).c_str());
            }
            ImGui::Checkbox("inspector (F2)", &show_inspector_);
            ImGui::SameLine();
            ImGui::Checkbox("diagnostics (F4)", &show_diagnostics_);
        }
        if (ImGui::CollapsingHeader("Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
            const dvec3 eye = follow_ ? camera_.position + ship : camera_.position;
            ImGui::Text("position (%.1f, %.1f, %.1f) m", eye.x, eye.y, eye.z);
            camera_frame_ui();
            ImGui::Text("yaw %.1f, pitch %.1f deg", glm::degrees(controller_.yaw()),
                        glm::degrees(controller_.pitch()));
            constexpr f64 min_speed = slowest_flight;
            constexpr f64 max_speed = fastest_flight;
            ImGui::SliderScalar("speed (wheel)", ImGuiDataType_Double, &controller_.speed,
                                &min_speed, &max_speed, "%.4g m/s", ImGuiSliderFlags_Logarithmic);
            bool follow = follow_;
            if (ImGui::Checkbox("follow the ship (F)", &follow)) {
                set_follow(follow);
            }
            ImGui::TextDisabled("Hold the right mouse button to fly");
        }
        if (ImGui::CollapsingHeader("Debug drawing (F3)")) {
            DebugView& view = world_.resources().get<DebugView>();
            ImGui::Checkbox("on", &view.enabled);
            ImGui::BeginDisabled(!view.enabled);
            ImGui::Checkbox("grid", &view.grid);
            ImGui::SameLine();
            ImGui::Checkbox("vectors", &view.vectors);
            ImGui::SetItemTooltip("The ship's velocity (green: where it is in a second) and "
                                  "acceleration (orange: what it gains in a second)");
            ImGui::SameLine();
            ImGui::Checkbox("trails", &view.trails);
            ImGui::SameLine();
            ImGui::Checkbox("orbits", &view.orbits);
            ImGui::SetItemTooltip("Orbits on rails, spheres of influence, Lagrange points "
                                  "(green: stable) and where coasting craft will go");
            ImGui::Checkbox("bounds", &view.bounds);
            ImGui::SameLine();
            ImGui::Checkbox("axes", &view.axes);
            ImGui::SameLine();
            ImGui::Checkbox("voxel chunks", &view.chunks);
            ImGui::EndDisabled();
            ImGui::Text("%u lines last frame", stats.debug_lines);
        }
        if (ImGui::CollapsingHeader("Lighting and sky")) {
            DebugView& view = world_.resources().get<DebugView>();
            ImGui::Checkbox("shadows", &view.shadows);
            ImGui::SameLine();
            ImGui::Checkbox("shadow cascades", &view.cascades);
            ImGui::SetItemTooltip("Tint each cascade: red, green, blue, yellow from near to far");
            ImGui::Text("%u cascades, %u meshlets drawn into them", stats.shadow_cascades,
                        stats.shadow_draws);
            ImGui::TextUnformatted("Not drawn:");
            ImGui::SameLine();
            ImGui::Checkbox("outside", &view.culling.outside);
            ImGui::SameLine();
            ImGui::Checkbox("facing away", &view.culling.facing_away);
            ImGui::SameLine();
            ImGui::Checkbox("hidden", &view.culling.hidden);
            ImGui::SetItemTooltip("What the GPU leaves out; the picture stays the same without");
            ImGui::SliderFloat("detail", &view.detail_pixels, 0.0F, 20.0F, "%.1f px");
            ImGui::SetItemTooltip("How far off a mesh's coarser levels may be; 0: none is drawn");
            ImGui::Text("%u in less than full detail, %u moved by joints", stats.coarser_instances,
                        stats.moved_instances);
            if (renderer_->traces_rays()) {
                ImGui::TextUnformatted("Rays:");
                ImGui::SameLine();
                ImGui::Checkbox("shadows##rays", &view.rays.shadows);
                ImGui::SameLine();
                ImGui::Checkbox("reflections##rays", &view.rays.reflections);
                if (view.rays.any()) {
                    constexpr u32 fewest = 1;
                    constexpr u32 most = 16;
                    ImGui::SliderScalar("shadow rays", ImGuiDataType_U32, &view.rays.shadow_samples,
                                        &fewest, &most);
                    ImGui::SliderScalar("reflection rays", ImGuiDataType_U32,
                                        &view.rays.reflection_samples, &fewest, &most);
                    ImGui::Text("%u things in their way; %zu structures, %.1f MiB; %u built",
                                stats.ray_instances, stats.ray_structures,
                                static_cast<f64>(stats.ray_bytes) / (1024.0 * 1024.0),
                                stats.ray_builds);
                }
            } else {
                ImGui::TextDisabled("This GPU traces no rays");
            }
            ImGui::Checkbox("space effects", &view.effects);
            ImGui::SetItemTooltip("Air, rings, nebulae, plumes, and what comes before the sun");
            ImGui::Text("%u stars; sky baked %u times", stats.stars, stats.sky_bakes);
            ImGui::Text("exposure %+.2f stops", static_cast<f64>(stats.exposure_stops));
            ImGui::TextDisabled("Edit assets/sandbox/environment.env.json to change them");
        }
        voxel_stats_ui(world_);
        damage_stats_ui(world_);
        orbits_ui(world_, frame.loop.clock().sim_time());
        orbit_lab_ui(world_);
        gravity_ui(world_);
        particles_ui(world_);
        terrain_ui(world_);
        rigid_body_ui(world_);
        ImGui::Checkbox("ImGui demo window", &show_demo_);
        ImGui::End();
    }

    void time_warp_ui(FixedStepClock& clock, const LoopStats& loop) {
        const f64 scale = clock.time_scale();
        ImGui::SameLine();
        if (ImGui::Button("slower ([)")) {
            clock.set_time_scale(next_time_scale(scale, false));
        }
        ImGui::SameLine();
        if (ImGui::Button("faster (])")) {
            clock.set_time_scale(next_time_scale(scale, true));
        }
        ImGui::SameLine();
        if (ImGui::Button("x1 (\\)")) {
            clock.set_time_scale(1.0);
        }
        if (const auto epoch = astro::epoch_of(world_); epoch && *epoch) {
            ImGui::TextUnformatted(time_text(clock.sim_time()).c_str());
        }
        ImGui::Text("t = %.2f s (%.3g days), time scale x%g", clock.sim_time(),
                    clock.sim_time() / 1.0_day, scale);
        ImGui::Text("running at x%.4g: %.0f ticks/s of %.4g s", loop.time_scale,
                    loop.ticks_per_second, static_cast<f64>(clock.stride()) * clock.tick_seconds());
        if (clock.limited()) {
            ImGui::TextColored(ImVec4(1.0F, 0.8F, 0.4F, 1.0F), "held to x%.4g by the %s",
                               clock.running_scale(), warp_limit_.what.c_str());
            ImGui::SetItemTooltip("It cannot take longer ticks without a hitch. Switching its "
                                  "system off (World, above) lifts the limit.");
        }
    }

    /// The inspector's selection, outlined over everything: its axes and bounding sphere.
    void outline_selection(f64 alpha) {
        const ecs::Entity selected = inspector_.selected();
        if (!show_inspector_ || !world_.registry().valid(selected) ||
            !world_.registry().all_of<ecs::WorldTransform>(selected) ||
            !world_.resources().get<DebugView>().enabled) {
            return;
        }
        const ecs::Transform at = world_.resources().get<RenderFrame>().place(
            world_.registry(), selected,
            ecs::interpolated_world_transform(world_.registry(), selected, alpha));
        f64 radius = 1.0;
        if (const auto* model = world_.registry().try_get<Model>(selected)) {
            const RenderLibrary& library = world_.resources().get<RenderLibrary>();
            if (const auto mesh = library.meshes.find(model->mesh); mesh != library.meshes.end()) {
                const dvec3 scale = glm::abs(at.scale);
                radius =
                    static_cast<f64>(mesh->second.radius) * std::max({scale.x, scale.y, scale.z});
            }
        }
        auto& draw = world_.resources().get<render::DebugDraw>();
        draw.sphere(at.position, radius, render::debug_colors::selection, 32,
                    render::DepthTest::Off);
        draw.axes(at.position, at.rotation, radius * 1.5, render::DepthTest::Off);
    }

    /// What the camera follows: the piloted craft, or else the ship.
    [[nodiscard]] ecs::Entity followed() const {
        const ecs::Entity piloted = world_.resources().get<InputFocus>().piloted;
        return world_.alive(piloted) ? piloted : ship_;
    }

    void set_follow(bool follow) {
        if (follow == follow_ || (follow && !world_.alive(followed()))) {
            return;
        }
        follow_ = follow;
        // Keep the view where it is: switch between frame and followed-relative positions.
        // Following, the camera is in the followed entity's frame.
        if (follow_) {
            const ecs::Entity frame = ecs::frame_of(world_.registry(), followed());
            move_camera_to_frame(world_.resources().get<RenderFrame>().frames, frame);
            camera_.position -= ship_shown_;
        } else {
            camera_.position += ship_shown_;
        }
        PLATO_LOG_INFO("Camera {} the {}", follow_ ? "follows" : "stops following",
                       followed() == ship_ ? "ship" : "craft");
    }

    /// Loads the scenario of the tour's stage as the scene.
    bool load_tour_stage(const Tour& tour, MainLoop& loop) {
        const std::string& name = tour.stage().scenario;
        auto scenario = services().assets->load_now<sim::ScenarioDef>(name);
        if (!scenario) {
            PLATO_LOG_ERROR("The tour's scenario {}: {}", name, scenario.error());
            return false;
        }
        std::optional<f64>& date = world_.resources().get<SceneServices>().date;
        const std::optional<f64> given = date;
        if (tour.stage().today && !date) {
            date = astro::tdb_now();
        }
        const bool in = replace_scene((*scenario)->world, std::format("Scenario {}", name), loop);
        date = given;
        if (!in) {
            return false;
        }
        scene_ = {}; // the asset the world was made from is not this one any more
        scene_version_ = scene_.version();
        return true;
    }

    void end_tour(FixedStepClock& clock) {
        tour_.reset();
        controller_.attach(camera_);
        clock.set_time_scale(std::clamp(clock.time_scale(), slowest_scale, fastest_scale));
    }

    /// Goes on with the tour by this frame, into its next scenario if it is time for that.
    void update_tour(const Frame& frame) {
        if (!tour_) {
            return;
        }
        FixedStepClock& clock = frame.loop.clock();
        if (tour_record_) {
            record_tour_step(frame);
            return;
        }
        if (actions().down(fly_action)) {
            PLATO_LOG_INFO("The camera is yours; J starts the tour again");
            // At a speed that suits where it is.
            controller_.speed = std::clamp(0.5 * tour_distance_, slowest_flight, fastest_flight);
            end_tour(clock);
            return;
        }
        // A frame that took long, such as one that loads a scenario, does not skip ahead.
        const f64 dt = clock.paused() ? 0.0 : std::min(frame.real_dt, 0.05);
        if (tour_->advance(dt) && !load_tour_stage(*tour_, frame.loop)) {
            end_tour(clock);
            return;
        }
        clock.set_time_scale(tour_->time_scale());
    }

    /// --tour-record: the world stands still; once the ground is all there, a picture, a step
    /// on, a picture.
    void record_tour_step(const Frame& frame) {
        frame.loop.clock().set_paused(true);
        if (!capture_path_.empty()) {
            return; // still on its way
        }
        if (std::exchange(tour_moves_, false)) {
            if (tour_->advance(tour_record_->step) && !load_tour_stage(*tour_, frame.loop)) {
                frame.loop.request_quit();
                return;
            }
            tour_ticks_ = tour_record_->ticks;
        }
        if (tour_ticks_ > 0) {
            --tour_ticks_;
            frame.loop.clock().step_once();
            return;
        }
        if (tour_pictures_ == tour_record_->count) {
            frame.loop.request_quit();
            return;
        }
        u64 wanted = 0;
        for (const auto& [entity, planet] : world_.resources().get<TerrainRendering>().planets) {
            wanted += planet.wanted;
        }
        settled_frames_ = wanted == 0 ? settled_frames_ + 1 : 0;
        if (settled_frames_ < (tour_pictures_ == 0 ? 30U : 4U)) {
            return;
        }
        screenshot(tour_record_->folder / std::format("frame_{:03}.png", tour_pictures_++));
        if (capture_path_.empty()) {
            frame.loop.request_quit(); // it cannot take any
        }
        // On from here once it is taken: the camera moves in the next frame's update.
        settled_frames_ = 0;
        tour_moves_ = true;
    }

    /// Puts the camera where the tour has it, the frames being where they are shown.
    void follow_tour(const sim::Frames& frames) {
        const auto view = tour_->view(frames);
        if (!view) {
            PLATO_LOG_ERROR("The tour ends: {}", view.error());
            tour_.reset();
            controller_.attach(camera_);
            update_camera_frame(frames);
            return;
        }
        camera_frame_ = view->frame;
        camera_.position = view->position;
        camera_.orientation = view->orientation;
        tour_distance_ = view->distance;
        ground_.reset();
    }

    /// What the tour is showing, how far off, and the date there.
    void caption_ui(const Frame& frame) {
        if (!tour_ || tour_->caption().empty()) {
            return;
        }
        std::string details;
        if (tour_->stage().measured) {
            details = length_text(tour_distance_) + " away";
        }
        if (const auto epoch = astro::epoch_of(world_); epoch && *epoch) {
            details += (details.empty() ? "" : "   ") + time_text(frame.loop.clock().sim_time());
        }
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5F,
                                       viewport->WorkPos.y + viewport->WorkSize.y - 24.0F),
                                ImGuiCond_Always, ImVec2(0.5F, 1.0F));
        ImGui::SetNextWindowBgAlpha(0.45F);
        if (ImGui::Begin("Tour", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                             ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
            ImGui::TextUnformatted(tour_->caption().c_str());
            if (!details.empty()) {
                ImGui::TextDisabled("%s", details.c_str());
            }
        }
        ImGui::End();
    }

    /// Tab: the keys fly the scene's craft (the first with plato.CraftControls), or the
    /// ship again. A camera that follows follows what the keys fly.
    void toggle_pilot() {
        InputFocus& focus = world_.resources().get<InputFocus>();
        // Each craft in turn, then none (the ship again).
        const ecs::Entity after = world_.alive(focus.piloted) ? focus.piloted : ecs::null_entity;
        ecs::Entity next = ecs::null_entity;
        for (const ecs::Entity entity :
             world_.registry().view<physics::Craft, physics::CraftControls>()) {
            if ((after == ecs::null_entity || entity > after) &&
                (next == ecs::null_entity || entity < next)) {
                next = entity;
            }
        }
        if (next == ecs::null_entity && after == ecs::null_entity) {
            PLATO_LOG_INFO("No craft to fly: none has plato.Craft and plato.CraftControls");
            return;
        }
        const bool following = follow_;
        set_follow(false);
        if (focus.piloted != ecs::null_entity && world_.alive(focus.piloted)) {
            world_.registry().get<physics::CraftControls>(focus.piloted).translate = dvec3(0.0);
            world_.registry().get<physics::CraftControls>(focus.piloted).rotate = dvec3(0.0);
        }
        focus.piloted = next;
        if (world_.alive(followed())) {
            ship_shown_ = ecs::compute_world_transform(world_.registry(), followed()).position;
        }
        set_follow(following);
        if (next == ecs::null_entity) {
            PLATO_LOG_INFO("The keys fly the ship again");
        } else {
            const auto* name = world_.registry().try_get<ecs::Name>(next);
            PLATO_LOG_INFO("Flying {}: WASD and Space/Left Ctrl move it, the arrows pitch and "
                           "yaw, Q/E roll; T holds its velocity; Tab gives the keys back",
                           name != nullptr ? std::format("'{}'", name->value) : "the craft");
        }
    }

    /// The camera's frame, by name ("world" for the root).
    /// Where the camera is, as a plato.Focus (ADR 0030): bodies near it leave their rails.
    /// It is at the followed ship when the camera follows one.
    void place_viewpoint() {
        ecs::Registry& registry = world_.registry();
        if (!world_.alive(viewpoint_)) {
            viewpoint_ = world_.create();
            registry.emplace<ecs::Name>(viewpoint_, "camera viewpoint");
            registry.emplace<ecs::Transform>(viewpoint_);
            registry.emplace<sim::Focus>(viewpoint_);
        }
        ecs::Entity frame = camera_frame_;
        dvec3 position = camera_.position;
        if (follow_ && world_.alive(followed())) {
            frame = ecs::parent_of(registry, followed());
            position = registry.get<ecs::Transform>(followed()).position;
        }
        if (frame != ecs::null_entity && !registry.valid(frame)) {
            return; // its frame went (a reload): placed next frame
        }
        if (ecs::parent_of(registry, viewpoint_) != frame) {
            if (auto moved = ecs::set_parent(world_, viewpoint_, frame); !moved) {
                return;
            }
        }
        registry.get<ecs::Transform>(viewpoint_).position = position;
    }

    [[nodiscard]] std::string camera_frame_name() const {
        return world_.resources().get<RenderFrame>().frames.name(camera_frame_);
    }

    /// Re-expresses the camera (not following the ship) in `frame`: it stays where it
    /// is, looking where it looks.
    void move_camera_to_frame(const sim::Frames& frames, ecs::Entity frame) {
        if (frame == camera_frame_) {
            return;
        }
        camera_.position = frames.point(camera_.position, camera_frame_, frame);
        camera_.orientation = frames.tree().orientation(camera_.orientation,
                                                        frames.id(camera_frame_), frames.id(frame));
        camera_frame_ = frame;
        controller_.attach(camera_);
    }

    /// Keeps the camera's frame valid, and moves the camera into whichever frame it has
    /// flown into or out of (by their extents), unless it follows the ship.
    void update_camera_frame(const sim::Frames& frames) {
        const ecs::Registry& registry = world_.registry();
        if (camera_frame_ != ecs::null_entity &&
            (!registry.valid(camera_frame_) ||
             !registry.all_of<sim::ReferenceFrame>(camera_frame_))) {
            camera_frame_ =
                ecs::null_entity; // the frame went (a reload): start again from the world
        }
        if (follow_) {
            // In the followed entity's frame, wherever it goes: the camera's offset from it
            // and its view turned into the new frame's axes.
            const ecs::Entity frame =
                world_.alive(followed()) ? ecs::frame_of(registry, followed()) : camera_frame_;
            if (frame != camera_frame_) {
                const std::string from = frames.name(camera_frame_);
                camera_.position = frames.direction(camera_.position, camera_frame_, frame);
                camera_.orientation = frames.tree().orientation(
                    camera_.orientation, frames.id(camera_frame_), frames.id(frame));
                camera_frame_ = frame;
                controller_.attach(camera_);
                PLATO_LOG_INFO("Camera followed into frame '{}' from '{}'", frames.name(frame),
                               from);
            }
            return;
        }
        if (!auto_frames_) {
            return;
        }
        const sim::Frames::Located at = frames.locate(camera_.position, camera_frame_);
        if (at.frame != camera_frame_) {
            const std::string from = frames.name(camera_frame_);
            move_camera_to_frame(frames, at.frame);
            PLATO_LOG_INFO("Camera moved from frame '{}' into '{}' ({})", from,
                           frames.name(camera_frame_),
                           sim::to_string(frames.tree().kind(frames.id(camera_frame_))));
        }
    }

    bool find_and_jump_to(std::string_view name) {
        const sim::Frames frames = sim::Frames::build(world_.registry());
        for (const ecs::Entity frame : frames.entities()) {
            if (frames.name(frame) == name) {
                jump_camera_to(frames, frame);
                return true;
            }
        }
        return name == "world" && (jump_camera_to(frames, ecs::null_entity), true);
    }

    void jump_camera_to(const sim::Frames& frames, ecs::Entity frame) {
        set_follow(false);
        camera_frame_ = frame;
        // Far enough back to see what the frame holds (its models, and the frame's own;
        // an orbit lab's orbit), and still inside its extent.
        const ecs::Registry& registry = world_.registry();
        const auto* library = world_.resources().find<RenderLibrary>();
        f64 radius = 0.0;
        for (auto [entity, model] : registry.view<Model>().each()) {
            const bool own = entity == frame;
            if (!own && ecs::frame_of(registry, entity) != frame) {
                continue;
            }
            const ecs::Transform at = ecs::compute_world_transform(registry, entity);
            f64 size = 1.0;
            if (library != nullptr) {
                if (const auto mesh = library->meshes.find(model.mesh);
                    mesh != library->meshes.end()) {
                    size = static_cast<f64>(mesh->second.radius);
                }
            }
            const dvec3 scale = glm::abs(at.scale);
            radius = std::max(radius, (own ? 0.0 : glm::length(at.position)) +
                                          size * std::max({scale.x, scale.y, scale.z}));
        }
        for (const ecs::Entity entity : registry.view<Terrain>()) {
            const bool own = entity == frame;
            if (own || ecs::frame_of(registry, entity) == frame) {
                const f64 out =
                    own ? 0.0
                        : glm::length(ecs::compute_world_transform(registry, entity).position);
                radius = std::max(radius, out + terrain_radius(world_, entity));
            }
        }
        for (auto [entity, system] : registry.view<sim::ParticleSystem>().each()) {
            if (entity == frame || ecs::frame_of(registry, entity) == frame) {
                const f64 out =
                    entity == frame
                        ? 0.0
                        : glm::length(ecs::compute_world_transform(registry, entity).position);
                radius = std::max(radius, out + sim::particle_extent(system));
            }
        }
        if (const auto* lab = registry.try_get<OrbitLab>(frame)) {
            radius = std::max(radius, lab->semi_major_axis);
        }
        const f64 extent = frames.tree().extent(frames.id(frame));
        if (registry.all_of<sim::Orbit>(frame)) {
            radius = std::max(radius, extent); // a moon: with its sphere of influence
        }
        f64 distance = radius > 0.0 ? radius * 2.5 : 40.0;
        if (extent > 0.0) {
            distance = std::min(distance, extent * 0.9);
        }
        camera_.position = glm::normalize(dvec3(0.0, 0.35, 1.0)) * distance;
        controller_.set_up(camera_, dvec3(0.0, 1.0, 0.0), false);
        controller_.look_at(camera_, dvec3(0.0));
        PLATO_LOG_INFO("Camera jumped to frame '{}'", frames.name(frame));
    }

    void camera_frame_ui() {
        const sim::Frames& frames = world_.resources().get<RenderFrame>().frames;
        const sim::FrameTree& tree = frames.tree();
        const sim::FrameId id = frames.id(camera_frame_);
        ImGui::Text("frame: %s (%s, %u deep)", tree.name(id).c_str(), sim::to_string(tree.kind(id)),
                    tree.depth(id));
        if (frames.entities().empty()) {
            return;
        }
        if (ImGui::BeginCombo("jump to", tree.name(id).c_str())) {
            if (ImGui::Selectable("world", camera_frame_ == ecs::null_entity)) {
                jump_camera_to(frames, ecs::null_entity);
            }
            for (const ecs::Entity frame : frames.entities()) {
                const sim::FrameId each = frames.id(frame);
                const std::string label =
                    std::format("{}{} ({})", std::string(2 * (tree.depth(each) - 1), ' '),
                                tree.name(each), sim::to_string(tree.kind(each)));
                if (ImGui::Selectable(label.c_str(), frame == camera_frame_)) {
                    jump_camera_to(frames, frame);
                }
            }
            ImGui::EndCombo();
        }
        ImGui::Checkbox("change frames by distance", &auto_frames_);
        ImGui::SetItemTooltip("Fly into a frame's extent and the camera moves into it; out past "
                              "%.1fx and it moves back out",
                              sim::FrameTree::leave_factor);
    }

    /// Near a planet with ground: up is away from it, the camera stays above the surface,
    /// and flying slows down on the way in (update_camera).
    void meet_the_ground(f64 alpha) {
        const ecs::Entity frame_before = std::exchange(ground_frame_, camera_frame_);
        const f64 leaning_before = std::exchange(leaning_, 0.0);
        ground_.reset();
        if (follow_) {
            return;
        }
        ground_ = ground_near(world_, camera_.position, alpha);
        if (!ground_) {
            return;
        }
        if (start_over_) {
            place_over(*std::exchange(start_over_, std::nullopt), alpha);
        }
        // Far inside it (a scene that starts its camera at the origin): out to where all of
        // it is in view.
        if (ground_->altitude < -0.1 * ground_->radius) {
            camera_.position =
                ground_->centre + glm::normalize(dvec3(0.0, 0.35, 1.0)) * (3.0 * ground_->radius);
            controller_.set_up(camera_, dvec3(0.0, 1.0, 0.0), false);
            controller_.look_at(camera_, ground_->centre);
            ground_ = ground_near(world_, camera_.position, alpha);
            if (!ground_) {
                return;
            }
        }
        // On the ground, or nearly: eye height above it.
        constexpr f64 eye_height = 1.7;
        if (ground_->altitude < eye_height) {
            camera_.position += ground_->up * (eye_height - ground_->altitude);
            ground_->altitude = eye_height;
        }
        // From half a radius up to a tenth, up turns from the frame's to the ground's. Close
        // in the view turns with it, so flying level follows the ground round.
        const f64 high = ground_->altitude / ground_->radius;
        const f64 t = std::clamp((0.5 - high) / 0.4, 0.0, 1.0);
        leaning_ = t * t * (3.0 - 2.0 * t);
        if (leaning_ <= 0.0 && leaning_before <= 0.0) {
            return;
        }
        const dvec3 up = glm::mix(dvec3(0.0, 1.0, 0.0), ground_->up, leaning_);
        const bool carry =
            leaning_ >= 1.0 && leaning_before >= 1.0 && frame_before == camera_frame_;
        controller_.set_up(camera_, glm::length(up) > 1e-3 ? up : ground_->up, carry);
    }

    void place_over(const OverGround& over, f64 alpha) {
        const f64 latitude = glm::radians(over.latitude);
        const f64 longitude = glm::radians(over.longitude);
        const dvec3 out(std::cos(latitude) * std::sin(longitude), std::sin(latitude),
                        std::cos(latitude) * std::cos(longitude));
        const dvec3 east(std::cos(longitude), 0.0, -std::sin(longitude));
        const dvec3 north = glm::cross(out, east);
        const f64 heading = glm::radians(over.heading);
        const f64 pitch = glm::radians(over.pitch);
        const dvec3 ahead =
            (north * std::cos(heading) + east * std::sin(heading)) * std::cos(pitch) +
            out * std::sin(pitch);
        // Over the sphere first, then to the height asked for above what is there.
        const dvec3 centre = ground_->centre;
        const dquat axes = ground_->axes;
        camera_.position = centre + axes * out * ground_->radius;
        const auto there = ground_near(world_, camera_.position, alpha);
        if (!there) {
            return;
        }
        camera_.position += there->up * (over.altitude - there->altitude);
        ground_ = ground_near(world_, camera_.position, alpha);
        controller_.set_up(camera_, axes * out, false);
        controller_.look_at(camera_, camera_.position + axes * ahead);
    }

    /// Fly the camera this frame (real time). Returns whether the mouse is flying it,
    /// in which case the movement keys belong to the camera.
    /// The ray under the mouse (through the screen's centre while flying), for the voxel
    /// tool, and whether to carve or build there this frame.
    void update_voxel_cursor(const InputState& input, bool ui_has_mouse, u64 frame) {
        VoxelCursor& cursor = world_.resources().get<VoxelCursor>();
        cursor.carve = actions().pressed(voxel_carve_action);
        cursor.build = actions().pressed(voxel_build_action);
        if (switch_stress_) {
            // At different paces, so that each happens with and without the others.
            DebugView& view = world_.resources().get<DebugView>();
            view.rays.shadows = frame / 7 % 2 == 1;
            view.rays.reflections = frame / 11 % 2 == 1;
            world_.resources().get<VoxelRendering>().octrees = frame / 31 % 2 == 1;
        }
        if (voxel_stress_) {
            // From the camera toward a random point near the centre of the voxel body
            // nearest it: carve every 12th frame, build 6 frames later.
            const RenderFrame& render_frame = world_.resources().get<RenderFrame>();
            const dvec3 eye = camera_.position + (follow_ ? ship_shown_ : dvec3(0.0));
            ecs::Entity entity = ecs::null_entity;
            dvec3 centre(0.0);
            for (const ecs::Entity body : world_.registry().view<Voxels>()) {
                const dvec3 at = render_frame
                                     .place(world_.registry(), body,
                                            ecs::compute_world_transform(world_.registry(), body))
                                     .position;
                if (entity == ecs::null_entity ||
                    glm::length(at - eye) < glm::length(centre - eye)) {
                    entity = body;
                    centre = at;
                }
            }
            if (entity != ecs::null_entity) {
                const dvec3 target = centre + voxel_stress_random_.unit_vector() *
                                                  voxel_stress_random_.uniform(0.0, 4.0);
                cursor.active = true;
                cursor.origin = eye;
                cursor.direction = glm::normalize(target - cursor.origin);
                cursor.carve = frame % 12 == 0;
                cursor.build = frame % 12 == 6;
                return;
            }
        }
        const ivec2 size = window_ != nullptr ? window_->size() : ivec2(0);
        cursor.active = window_ != nullptr && !ui_has_mouse && size.x > 0 && size.y > 0;
        if (!cursor.active) {
            return;
        }
        render::Camera view = camera_;
        if (follow_) {
            view.position += ship_shown_; // as drawn last frame
        }
        dvec2 ndc(0.0); // screen centre
        if (!window_->relative_mouse_mode()) {
            const vec2 mouse = input.mouse_position();
            ndc = dvec2(2.0 * static_cast<f64>(mouse.x) / size.x - 1.0,
                        1.0 - 2.0 * static_cast<f64>(mouse.y) / size.y);
        }
        const f64 tan_half = std::tan(view.vertical_fov * 0.5);
        const f64 aspect = static_cast<f64>(size.x) / size.y;
        cursor.origin = view.position;
        cursor.direction =
            glm::normalize(view.forward() + view.right() * (ndc.x * tan_half * aspect) +
                           view.up() * (ndc.y * tan_half));
    }

    bool update_camera(f64 real_dt) {
        if (actions().pressed(follow_action)) {
            set_follow(!follow_);
        }
        if (window_ != nullptr && actions().pressed(fly_action)) {
            window_->set_relative_mouse_mode(true);
        }
        if (window_ != nullptr && actions().released(fly_action)) {
            window_->set_relative_mouse_mode(false);
        }
        const bool flying = actions().down(fly_action);

        render::FreeFlyController::Controls controls;
        const auto dt = static_cast<f32>(real_dt);
        // Gamepad stick: up is negative, and pushing up should look up.
        controls.look = vec2(actions().value(stick_x_action), -actions().value(stick_y_action)) *
                        (stick_look_rate * dt);
        if (flying) {
            // Screen y grows downward; moving the mouse up looks up.
            controls.look +=
                vec2(actions().value(mouse_x_action), -actions().value(mouse_y_action)) *
                mouse_look_rate;
            controls.move = vec3(actions().value(move_x_action), actions().value(move_y_action),
                                 actions().value(move_z_action));
            controls.boost = actions().down(fast_action) ? 5.0F : 1.0F;
            if (const f32 wheel = actions().value(speed_action); wheel != 0.0F) {
                controller_.speed =
                    std::clamp(controller_.speed * std::pow(1.25, static_cast<f64>(wheel)),
                               slowest_flight, fastest_flight);
            }
        }
        // Near the ground, no faster than would cross the height above it in about a second.
        const f64 speed = controller_.speed;
        if (ground_) {
            controller_.speed = std::min(speed, std::max(20.0, ground_->altitude));
        }
        controller_.update(camera_, controls, real_dt);
        controller_.speed = speed;
        return flying;
    }

    /// Deep-space navy at rest; the faster the ship goes, the more the colour leans
    /// toward its direction of travel (red/green from x/y). Kept dark so the stars stand
    /// out. Linear RGB.
    /// Deep space (`rest`) tinted by the ship's heading as it speeds up.
    static vec3 space_color(vec3 rest, const dvec3& velocity) {
        const f64 speed = glm::length(velocity);
        if (speed < 1e-9) {
            return rest;
        }
        const dvec3 direction = velocity / speed;
        const vec3 heading(static_cast<f32>(0.5 + 0.5 * direction.x),
                           static_cast<f32>(0.5 + 0.5 * direction.y), 0.6F);
        const auto amount = static_cast<f32>(1.0 - std::exp(-speed / 25.0));
        return glm::mix(rest, heading * 0.06F, amount);
    }

    Window* window_;
    render::Renderer* renderer_;
    ui::DebugUi* ui_;
    const reflect::TypeRegistry* types_;
    bool show_stats_ = true;
    bool show_inspector_ = false;
    bool show_diagnostics_ = false;
    ui::Inspector inspector_;
    bool show_demo_ = false;
    ui::FrameHistory frame_history_;
    ui::FrameHistory gpu_history_;
    bool render_failed_ = false;
    bool scripted_;
    std::optional<ResizeStress> stress_;
    bool voxel_stress_ = false;
    bool switch_stress_ = false;
    Pcg32 voxel_stress_random_{2026, 3};
    ecs::World world_;
    ecs::Schedule schedule_;
    ecs::Entity ship_;
    assets::AssetHandle<ecs::WorldDef> scene_; ///< rebuilt from when it is reloaded
    u32 scene_version_;
    std::filesystem::path save_path_;
    sim::WarpLimit warp_limit_;             ///< what holds time warp back now
    std::filesystem::path screenshot_path_; ///< --screenshot
    u64 screenshot_frame_ = 0;              ///< when to take it (0: never)
    std::filesystem::path capture_path_;    ///< where the capture under way goes
    u32 shots_taken_ = 0;

    render::Camera camera_;
    render::FreeFlyController controller_;
    bool follow_ = false;
    dvec3 ship_shown_{0.0};
    ecs::Entity camera_frame_ = ecs::null_entity; ///< the camera's frame; null: the world's
    ecs::Entity viewpoint_ = ecs::null_entity;    ///< the camera, as a plato.Focus
    bool auto_frames_ = true;                     ///< move the camera between frames as it flies
    std::optional<GroundNear> ground_;            ///< under the camera, as of the last frame
    ecs::Entity ground_frame_ = ecs::null_entity; ///< the camera's frame then
    f64 leaning_ = 0.0; ///< how far up is the ground's rather than the frame's (0-1)
    std::optional<OverGround> start_over_;
    std::optional<Tour> tour_; ///< it has the camera
    std::string tour_name_{default_tour};
    f64 tour_distance_ = 0.0; ///< from what it looks at, m
    std::optional<TourRecord> tour_record_;
    bool bloom_ = true; ///< --no-bloom: none, whatever the environment says
    u64 tour_pictures_ = 0;
    u64 tour_ticks_ = 0;      ///< still to go before the next picture
    bool tour_moves_ = false; ///< a picture was taken: on to where the next one is
    u32 settled_frames_ = 0;
    f64 title_timer_ = 0.0;
};

/// The headless run is constant acceleration from rest: x(t) = a t^2 / 2 exactly.
/// Semi-implicit Euler overshoots by a * dt * t / 2, a known, first-order error.
void report_headless_check(const ShipDef& ship, const ShipState& state, const RunSummary& summary,
                           f64 dt) {
    const f64 a = ship.max_thrust / ship.mass;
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

    // Types first: definitions are read through the registry.
    reflect::TypeRegistry types;
    if (auto registered = ecs::register_types(types)
                              .and_then([&] { return geometry::register_types(types); })
                              .and_then([&] { return texture::register_types(types); })
                              .and_then([&] { return render::register_types(types); })
                              .and_then([&] { return register_types(types); });
        !registered) {
        PLATO_LOG_FATAL("Could not register types: {}", registered.error());
        return EXIT_FAILURE;
    }
    // Outlives everything that runs work on it: the asset registry and the schedule.
    JobSystem jobs({.worker_threads = options.threads});
    PLATO_LOG_INFO("Jobs: {} threads; systems run {}", jobs.thread_count(),
                   options.parallel ? "in parallel where they can" : "one at a time");
    const bool watch_assets = options.hot_reload && !options.headless;
    auto asset_registry = assets::AssetRegistry::create(
        {.types = &types,
         .jobs = &jobs,
         .root = assets::find_asset_root(executable_directory(), watch_assets),
         .hot_reload = watch_assets});
    if (!asset_registry) {
        PLATO_LOG_FATAL("Could not start the asset registry: {}", asset_registry.error());
        return EXIT_FAILURE;
    }
    ecs::ComponentTypes components(types);
    if (auto added = add_components(components); !added) {
        PLATO_LOG_FATAL("Could not list the saved components: {}", added.error());
        return EXIT_FAILURE;
    }
    // The scene: the asset (rebuilt when its file changes), or a world file or scenario
    // named on the command line.
    assets::AssetHandle<ecs::WorldDef> scene_asset;
    std::optional<ecs::WorldDef> scene_file;
    if (!options.world.empty() && !options.scenario.empty()) {
        PLATO_LOG_FATAL("--world or --scenario, not both");
        return EXIT_FAILURE;
    }
    if (!options.scenario.empty()) {
        auto read = files::read_text(options.scenario).and_then([&](const std::string& text) {
            return reflect::from_json<sim::ScenarioDef>(types, text);
        });
        if (!read) {
            PLATO_LOG_FATAL("Could not read the scenario {}: {}", options.scenario, read.error());
            return EXIT_FAILURE;
        }
        // Its world; the run's length and record are simrun's.
        scene_file = std::move(read->world);
    } else if (options.world.empty()) {
        auto loaded = asset_registry->load_now<ecs::WorldDef>("sandbox.scene");
        if (!loaded) {
            PLATO_LOG_FATAL("Could not load the scene: {}", loaded.error());
            return EXIT_FAILURE;
        }
        scene_asset = std::move(*loaded);
    } else {
        auto read = files::read_text(options.world).and_then([&](const std::string& text) {
            return reflect::from_json<ecs::WorldDef>(types, text);
        });
        if (!read) {
            PLATO_LOG_FATAL("Could not read the world {}: {}", options.world, read.error());
            return EXIT_FAILURE;
        }
        scene_file = std::move(*read);
    }
    const ecs::WorldDef& scene = scene_file ? *scene_file : *scene_asset;
    const std::string scene_name =
        !options.scenario.empty() ? options.scenario
                                  : (scene_file ? options.world : std::string(scene_asset.name()));
    // Optional: without it, a boost leaves no puff.
    auto puff = asset_registry->load_now<ecs::PrefabDef>("sandbox.prefabs.puff");
    if (!puff) {
        PLATO_LOG_WARN("No exhaust puffs: {}", puff.error());
    }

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
                                 .gpu = rhi::parse_gpu_preference(options.gpu),
                                 .ray_query = options.ray_query},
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
        PLATO_LOG_INFO(
            "          . single step, [ ] time warp, \\ normal speed, V vsync, Esc quit;");
        PLATO_LOG_INFO("          hold right mouse to fly: mouse look, WASD/QE move, Shift fast,");
        PLATO_LOG_INFO("          wheel speed; right stick looks; F follows the ship;");
        PLATO_LOG_INFO("          J: a tour from a cockpit to the galaxies;");
        PLATO_LOG_INFO("          F1 stats panel, F2 inspector, F3 debug drawing, F4 diagnostics;");
        PLATO_LOG_INFO("          F5 quick-save, F9 quick-load, F12 screenshot;");
        PLATO_LOG_INFO("          Tab flies the shuttle: WASD, Space/Ctrl, arrows, Q/E, T");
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

    RenderLibrary render_library;
    if (renderer) {
        render_library =
            create_render_library(*renderer, *asset_registry,
                                  {.cooked_dir = executable_directory() / "cooked",
                                   .cook = !options.cooked_only,
                                   .watch = options.hot_reload && !options.cooked_only},
                                  jobs);
    }

    ecs::World world;
    init_world(world, make_actions(),
               {.assets = &*asset_registry,
                .components = &components,
                .kernels = executable_directory() / "kernels",
                .date = options.date,
                .puff = puff ? std::move(*puff) : assets::AssetHandle<ecs::PrefabDef>{}},
               std::move(render_library));
    init_particles(world, renderer ? &renderer->device() : nullptr);
    const auto ship = load_scene(world, scene);
    if (!ship) {
        PLATO_LOG_FATAL("Could not load the scene {}: {}", scene_name, ship.error());
        return EXIT_FAILURE;
    }
    if (options.date && options.tour.empty() && world.registry().view<astro::Epoch>().empty()) {
        PLATO_LOG_WARN("Ignoring --date: the scene has no date (a plato.Epoch) to change");
    }
    // The ship's definition, kept for the headless check.
    std::optional<ShipDef> ship_def;
    if (world.alive(*ship)) {
        ship_def = *world.registry().get<ShipTuning>(*ship).def;
        PLATO_LOG_INFO("{} types registered; scene {}: {} entities; ship {} kg, {} N", types.size(),
                       scene_name, world.size(), ship_def->mass, ship_def->max_thrust);
    } else {
        PLATO_LOG_INFO("{} types registered; scene {}: {} entities, no ship", types.size(),
                       scene_name, world.size());
    }

    const MainLoopConfig config{
        .mode = options.headless ? LoopMode::Headless : LoopMode::Windowed,
        .headless_pacing =
            options.realtime ? HeadlessPacing::RealTime : HeadlessPacing::AsFastAsPossible,
        .max_frames = options.frames,
        .max_ticks = options.ticks != 0 ? options.ticks : (options.headless ? 600 : 0),
    };
    MainLoop loop(*platform, config);
    loop.clock().set_sim_time(scene.time);
    loop.clock().set_time_scale(options.time_scale);
    SandboxApp app(window ? &*window : nullptr, renderer ? &*renderer : nullptr,
                   debug_ui ? &*debug_ui : nullptr, &types, std::move(world), *ship,
                   std::move(scene_asset), options.headless,
                   options.resize_stress && window ? std::optional<ResizeStress>(ResizeStress{})
                                                   : std::nullopt,
                   options.parallel ? &jobs : nullptr);
    if (options.inspector && debug_ui) {
        app.open_inspector();
    }
    if (options.diagnostics && debug_ui) {
        app.open_diagnostics();
    }
    if (!options.camera_frame.empty() && !app.start_camera_in(options.camera_frame)) {
        PLATO_LOG_WARN("No reference frame named '{}': the camera starts in the world's",
                       options.camera_frame);
    }
    if (!options.pilot.empty() && !app.start_piloting(options.pilot)) {
        PLATO_LOG_WARN("No craft named '{}' to fly (one with plato.Craft and "
                       "plato.CraftControls)",
                       options.pilot);
    }
    app.set_voxel_stress(options.voxel_stress);
    app.set_switch_stress(options.switch_stress);
    if (options.over) {
        app.start_over(*options.over);
    }
    if (options.eye) {
        app.set_eye(*options.eye);
    }
    if (!options.tour.empty()) {
        if (options.headless) {
            PLATO_LOG_WARN("Ignoring --tour: there is no camera without a window");
        } else if (!app.start_tour(options.tour, options.tour_from, loop)) {
            return EXIT_FAILURE;
        } else {
            app.hide_debug_drawing();
            if (options.tour_record) {
                app.record_tour(*options.tour_record);
            }
        }
    }
    if (!options.bloom) {
        app.turn_off_bloom();
    }
    if (!options.debug_draw) {
        app.hide_debug_drawing();
    }
    if (options.near_plane) {
        app.set_near(*options.near_plane);
    }
    if (!options.culling) {
        app.turn_off_culling();
    }
    if (!options.lods) {
        app.turn_off_lods();
    }
    if (options.rays.any()) {
        app.set_rays(options.rays);
    }
    if (options.octrees) {
        app.draw_octrees();
    }
    if (!options.effects) {
        app.turn_off_effects();
    }
    if (options.show_levels) {
        app.show_terrain_levels();
    }
    if (!options.screenshot.empty()) {
        // Near the end of a --frames run, leaving the GPU time to finish the frame;
        // otherwise once the scene has settled.
        app.schedule_screenshot(options.screenshot, options.frames > 10 ? options.frames - 6 : 120);
    }

    const RunSummary summary = loop.run(app);
    PLATO_LOG_INFO("Ran {} frames and {} ticks: {:.2f} simulated s in {:.3f} real s",
                   summary.frames, summary.ticks, summary.sim_seconds, summary.real_seconds);
    if (options.headless && ship_def) {
        report_headless_check(*ship_def, app.state(), summary, loop.clock().tick_seconds());
    }
    bool ok = !app.render_failed();
    if (!options.save_world.empty()) {
        if (auto saved = app.save_world_to(options.save_world, loop.clock().sim_time()); !saved) {
            PLATO_LOG_ERROR("Could not save the world: {}", saved.error());
            ok = false;
        }
    }
    if (!options.probe_csv.empty()) {
        if (auto written = app.write_probes_to(options.probe_csv); !written) {
            PLATO_LOG_ERROR("Could not write the probes' samples: {}", written.error());
            ok = false;
        }
    }

    if (renderer) {
        const rhi::ValidationCounts counts = renderer->device().validation_counts();
        const render::RendererStats stats = renderer->stats();
        PLATO_LOG_INFO("Presented {} frames, skipped {}, {} swapchain rebuilds, {} frames in "
                       "flight, {} deletions pending",
                       stats.frames_presented, stats.frames_skipped, stats.swapchain_rebuilds,
                       stats.frames_in_flight, stats.pending_deletions);
        PLATO_LOG_INFO("Shader reloads: {} applied, {} rejected", stats.shader_reloads,
                       stats.failed_shader_reloads);
        PLATO_LOG_INFO("Last frame: {} instances, {} meshlets in {} commands; {} meshes, {} bytes "
                       "uploaded",
                       stats.instances, stats.meshlets, stats.draw_commands, stats.meshes,
                       stats.uploaded_bytes);
        PLATO_LOG_INFO("Culling: {} meshlets drawn ({} triangles), {} outside, {} facing away, {} "
                       "hidden",
                       stats.draws, stats.triangles, stats.outside, stats.facing_away,
                       stats.hidden);
        PLATO_LOG_INFO("Materials: {}, {} pipelines, {} pipeline binds in the last frame",
                       stats.materials, stats.material_pipelines, stats.pipeline_binds);
        PLATO_LOG_INFO("Detail: {} instances in less than full, {} moved by joints; {} textures in "
                       "{} bytes",
                       stats.coarser_instances, stats.moved_instances, stats.textures,
                       stats.texture_bytes);
        PLATO_LOG_INFO("Debug lines: {} in the last frame", stats.debug_lines);
        PLATO_LOG_INFO("Shadows: {} cascades, {} meshlets drawn into them; {} stars, "
                       "sky baked {} times",
                       stats.shadow_cascades, stats.shadow_draws, stats.stars, stats.sky_bakes);
        PLATO_LOG_INFO("Render graph: {} passes ({} dropped) and {} barriers in the last frame; "
                       "{} images of its own in {} bytes",
                       stats.passes, stats.dropped_passes, stats.barriers, stats.transient_images,
                       stats.transient_bytes);
        app.report_particles();
        app.report_terrain();
        PLATO_LOG_INFO("Rays: {} instances, {} structures in {} bytes, {} built in the last frame",
                       stats.ray_instances, stats.ray_structures, stats.ray_bytes,
                       stats.ray_builds);
        const VoxelRendering& voxels = app.voxels();
        PLATO_LOG_INFO("Octrees: {} drawn, {} bytes; {} made ({:.2f} ms each on average)",
                       stats.octree_instances, stats.octree_bytes, voxels.trees_made,
                       voxels.trees_made > 0 ? voxels.tree_ms / static_cast<f64>(voxels.trees_made)
                                             : 0.0);
        PLATO_LOG_INFO(
            "Voxels: {} edits, {} chunk meshes made ({:.2f} ms each on average)", voxels.edits,
            voxels.meshes_made,
            voxels.meshes_made > 0 ? voxels.mesh_ms / static_cast<f64>(voxels.meshes_made) : 0.0);
        if (app.stress()) {
            app.stress()->report();
        }
        if (app.screenshot_pending()) {
            PLATO_LOG_WARN("A screenshot was asked for but never came back from the GPU");
        }
        if (renderer->device().validation_enabled()) {
            PLATO_LOG_INFO("Validation: {} errors, {} warnings", counts.errors, counts.warnings);
            ok = ok && counts.errors == 0;
        }
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
