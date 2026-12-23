// simrun: runs a scenario without a window, and writes what it records (ADR 0025).
//
//   simrun SCENARIO [--out FILE] [--duration S] [--date UTC] [--theta X]
//                   [--threads N] [--no-parallel] [--assets DIR] [--quiet]
//
//   SCENARIO       a plato.Scenario file (assets/scenarios/sun_earth_moon.scenario.json)
//   --out FILE     write the scenario's record as CSV (default: nothing written)
//   --duration S   run this long instead, s (a whole number of the scenario's ticks)
//   --date UTC     start a scenario of the real solar system on this date, such as
//                  2026-12-22T18:00:00Z, instead of its own
//   --theta X      every gravity system's Barnes-Hut opening angle instead of the
//                  scenario's: 0 (the direct sum) to 1
//   --threads N    worker threads (default: one fewer than the hardware threads)
//   --no-parallel  everything on this thread: the same results, bit for bit
//   --assets DIR   where prefabs are found (default: the folder the build's assets came
//                  from, else <bin>/assets)
//   --quiet        print only the result and failures
//
// Prints what it ran, the worst drift of each recorded gravity system, how far its tree (if
// it uses one) is from the direct sum at the end, and the state hash: a hash of the whole
// world at the end, equal only if the state is equal, bit for bit.
// Components it does not know (the sandbox's models) are skipped and named. Exits with 1
// if the scenario cannot be read or run.

#include <plato/assets/asset_registry.hpp>
#include <plato/astro/ephemeris_components.hpp>
#include <plato/astro/time_scales.hpp>
#include <plato/core/file.hpp>
#include <plato/core/jobs.hpp>
#include <plato/core/log.hpp>
#include <plato/ecs/component_types.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/platform/os.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/frames.hpp>
#include <plato/sim/nbody.hpp>
#include <plato/sim/particles.hpp>
#include <plato/sim/scenario.hpp>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace plato;

namespace {

/// One line to stdout (or stderr). Not std::println: with MinGW's libstdc++ that needs
/// the experimental library linked.
template <class... Args>
void println(std::format_string<Args...> fmt, Args&&... args) {
    std::fputs((std::format(fmt, std::forward<Args>(args)...) + "\n").c_str(), stdout);
}
template <class... Args>
void eprintln(std::format_string<Args...> fmt, Args&&... args) {
    std::fputs((std::format(fmt, std::forward<Args>(args)...) + "\n").c_str(), stderr);
}

struct Options {
    std::filesystem::path scenario;
    std::filesystem::path out;
    std::optional<f64> duration;
    std::optional<f64> date; ///< TDB seconds from J2000
    std::optional<f64> theta;
    std::optional<u32> threads;
    std::filesystem::path assets;
    bool parallel = true;
    bool quiet = false;
};

void usage() {
    println("usage: simrun SCENARIO [--out FILE] [--duration S] [--date UTC] [--theta X]\n"
            "                       [--threads N] [--no-parallel] [--assets DIR] [--quiet]");
}

template <class T>
std::optional<T> parse(std::string_view text) {
    T value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

/// Seconds, as people read them.
std::string duration_text(f64 seconds) {
    if (seconds >= 2.0 * 86'400.0) {
        return std::format("{:.2f} days", seconds / 86'400.0);
    }
    if (seconds >= 2.0 * 3600.0) {
        return std::format("{:.2f} h", seconds / 3600.0);
    }
    return std::format("{:.3f} s", seconds);
}

int run(const Options& options) {
    reflect::TypeRegistry types;
    if (auto registered = ecs::register_types(types)
                              .and_then([&] { return sim::register_types(types); })
                              .and_then([&] { return sim::register_scenario_types(types); })
                              .and_then([&] { return astro::register_types(types); });
        !registered) {
        eprintln("simrun: could not register types: {}", registered.error().message);
        return EXIT_FAILURE;
    }
    ecs::ComponentTypes components(types);
    if (auto added = components.add<ecs::Transform>()
                         .and_then([&] { return sim::add_components(components); })
                         .and_then([&] { return sim::add_scenario_components(components); })
                         .and_then([&] { return astro::add_components(components); });
        !added) {
        eprintln("simrun: could not list the components: {}", added.error().message);
        return EXIT_FAILURE;
    }

    auto scenario = files::read_text(options.scenario).and_then([&](const std::string& text) {
        return reflect::from_json<sim::ScenarioDef>(types, text);
    });
    if (!scenario) {
        eprintln("simrun: {}: {}", options.scenario.string(), scenario.error().message);
        return EXIT_FAILURE;
    }
    if (options.duration) {
        scenario->duration = *options.duration;
    }

    std::optional<JobSystem> jobs;
    jobs.emplace(JobSystemDesc{.worker_threads = options.threads.value_or(0)});
    const std::filesystem::path root = options.assets.empty()
                                           ? assets::find_asset_root(executable_directory(), true)
                                           : options.assets;
    auto registry = assets::AssetRegistry::create(
        {.types = &types, .jobs = &*jobs, .root = root, .hot_reload = false});
    if (!registry) {
        eprintln("simrun: assets in {}: {}", root.string(), registry.error().message);
        return EXIT_FAILURE;
    }

    const auto prepare = [&options](ecs::World& world, f64 time) {
        return astro::apply_initial_ephemerides(world, time, executable_directory() / "kernels",
                                                options.date);
    };
    auto started = sim::ScenarioRun::start(*scenario, {.components = &components,
                                                       .assets = &*registry,
                                                       .jobs = options.parallel ? &*jobs : nullptr,
                                                       .prepare = prepare,
                                                       .skip_unknown = true,
                                                       // Only rigid bodies meet the ground, and
                                                       // a scenario with any is refused here.
                                                       .harmless = {"plato.GroundCollider"}});
    if (!started) {
        eprintln("simrun: {}: {}", options.scenario.string(), started.error().message);
        return EXIT_FAILURE;
    }
    sim::ScenarioRun& run = **started;
    if (options.date && run.world().registry().view<astro::Epoch>().empty()) {
        eprintln("simrun: --date: the scenario has no date (a plato.Epoch) to change");
        return EXIT_FAILURE;
    }
    if (options.theta) {
        for (auto [entity, system] : run.world().registry().view<sim::GravitySystem>().each()) {
            system.theta = *options.theta;
        }
    }
    if (!options.quiet) {
        println("simrun: {}: {} in {} ticks of {} s, {} entities, {}", options.scenario.string(),
                duration_text(scenario->duration), run.ticks(), scenario->tick_length(),
                run.world().size(), options.parallel ? "in parallel" : "on one thread");
        if (!run.skipped().empty()) {
            std::string names;
            for (const std::string& name : run.skipped()) {
                names += (names.empty() ? "" : ", ") + name;
            }
            println("  skipped components it does not simulate: {}", names);
        }
        if (!run.world().registry().view<sim::ParticleSystem>().empty()) {
            println("  particle systems stay still here: a GPU moves them, in the sandbox");
        }
    }

    std::ofstream out;
    if (!options.out.empty()) {
        out.open(options.out, std::ios::binary | std::ios::trunc);
        if (!out) {
            eprintln("simrun: could not write {}", options.out.string());
            return EXIT_FAILURE;
        }
        out << run.csv_header();
    }

    std::vector<sim::Drift> worst(scenario->record.systems.size());
    const auto started_at = std::chrono::steady_clock::now();
    u64 rows = 0;
    u64 next_report = 1;
    while (true) {
        if (run.due() && (out.is_open() || !worst.empty())) {
            if (out.is_open()) {
                auto row = run.csv_row();
                if (!row) {
                    eprintln("simrun: at {} s: {}", run.time(), row.error().message);
                    return EXIT_FAILURE;
                }
                out << *row;
                ++rows;
            }
            auto drifts = run.drifts();
            if (!drifts) {
                eprintln("simrun: at {} s: {}", run.time(), drifts.error().message);
                return EXIT_FAILURE;
            }
            for (usize i = 0; i < worst.size(); ++i) {
                worst[i].energy = std::max(worst[i].energy, std::abs((*drifts)[i].energy));
                worst[i].momentum = std::max(worst[i].momentum, (*drifts)[i].momentum);
                worst[i].angular_momentum =
                    std::max(worst[i].angular_momentum, (*drifts)[i].angular_momentum);
            }
        }
        if (run.done()) {
            break;
        }
        run.step();
        if (!options.quiet && run.ticks_run() * 10 >= next_report * run.ticks()) {
            println("  {:3}%  t = {}", next_report * 10, duration_text(run.time()));
            next_report = run.ticks_run() * 10 / run.ticks() + 1;
        }
    }
    const f64 real =
        std::chrono::duration<f64>(std::chrono::steady_clock::now() - started_at).count();
    if (out.is_open()) {
        out.close();
        if (!out) {
            eprintln("simrun: could not finish writing {}", options.out.string());
            return EXIT_FAILURE;
        }
    }

    const auto hash = run.hash();
    if (!hash) {
        eprintln("simrun: the state hash: {}", hash.error().message);
        return EXIT_FAILURE;
    }
    println("ran {} in {:.3f} s real ({:.3g}x); {} rows{}", duration_text(scenario->duration), real,
            real > 0.0 ? scenario->duration / real : 0.0, rows,
            options.out.empty() ? std::string() : std::format(" to {}", options.out.string()));
    for (usize i = 0; i < worst.size(); ++i) {
        println("  {}: worst drift: energy {:.3e}, momentum {:.3e}, angular momentum {:.3e}",
                scenario->record.systems[i], worst[i].energy, worst[i].momentum,
                worst[i].angular_momentum);
    }
    const std::vector<sim::TreeError> trees = run.tree_errors();
    for (usize i = 0; i < trees.size(); ++i) {
        if (trees[i].samples > 0) {
            println("  {}: tree against direct sum, {} bodies: typical error {:.2e}, worst {:.2e}",
                    scenario->record.systems[i], trees[i].samples, trees[i].typical,
                    trees[i].worst);
        }
    }
    println("state hash: {:016x}", *hash);
    return EXIT_SUCCESS;
}

} // namespace

int main(int argc, char** argv) {
    const std::span<char*> args(argv, static_cast<usize>(argc));
    Options options;
    for (usize i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--out" && has_value) {
            options.out = args[++i];
        } else if (arg == "--duration" && has_value) {
            options.duration = parse<f64>(args[++i]);
            if (!options.duration) {
                eprintln("simrun: --duration takes seconds, not '{}'", args[i]);
                return EXIT_FAILURE;
            }
        } else if (arg == "--date" && has_value) {
            const auto date = astro::parse_utc(args[++i]);
            if (!date) {
                eprintln("simrun: --date: {}", date.error().message);
                return EXIT_FAILURE;
            }
            options.date = astro::tdb_of(*date);
        } else if (arg == "--theta" && has_value) {
            options.theta = parse<f64>(args[++i]);
            if (!options.theta || !(*options.theta >= 0.0 && *options.theta <= sim::max_theta)) {
                eprintln("simrun: --theta takes 0 to {}, not '{}'", sim::max_theta, args[i]);
                return EXIT_FAILURE;
            }
        } else if (arg == "--threads" && has_value) {
            options.threads = parse<u32>(args[++i]);
            if (!options.threads || *options.threads == 0) {
                eprintln("simrun: --threads takes a number above 0, not '{}'", args[i]);
                return EXIT_FAILURE;
            }
        } else if (arg == "--no-parallel") {
            options.parallel = false;
        } else if (arg == "--assets" && has_value) {
            options.assets = args[++i];
        } else if (arg == "--quiet") {
            options.quiet = true;
        } else if (arg == "--help" || arg == "-h") {
            usage();
            return EXIT_SUCCESS;
        } else if (!arg.starts_with("--") && options.scenario.empty()) {
            options.scenario = std::string(arg);
        } else {
            eprintln("simrun: unknown argument '{}'", arg);
            usage();
            return EXIT_FAILURE;
        }
    }
    if (options.scenario.empty()) {
        usage();
        return EXIT_FAILURE;
    }
    log::add_console_sink();
    log::set_level(options.quiet ? log::Level::Warn : log::Level::Info);
    return run(options);
}
