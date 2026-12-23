// plato-cook: cooks source assets into the files programs load.
//
//   plato-cook [--root DIR] [--out DIR] [--force] [--check] [--quiet]
//
//   --root DIR   the source assets (default: the folder the build's assets came from,
//                else <bin>/assets)
//   --out DIR    where cooked files go (default: <bin>/cooked)
//   --force      cook everything, even what is up to date
//   --check      cook nothing; exit with 1 if anything is stale (for CI)
//   --quiet      print only what was cooked, and failures
//
// Every plato.ImportedMesh definition under the root becomes <out>/<asset name>.pmesh, every
// plato.Texture <out>/<asset name>.ktx2.
// A file whose key (a hash of its settings and sources) still matches is left alone, so
// the build runs this every time (the plato_cook_assets target). Exits with 1 if any
// asset failed.

#include <plato/assets/asset_registry.hpp>
#include <plato/cook/cook.hpp>
#include <plato/core/jobs.hpp>
#include <plato/core/log.hpp>
#include <plato/geometry/shape.hpp>
#include <plato/platform/os.hpp>
#include <plato/reflect/registry.hpp>

#include <cstdio>
#include <cstdlib>
#include <format>
#include <span>
#include <string>
#include <string_view>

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
    std::filesystem::path root;
    std::filesystem::path out;
    bool force = false;
    bool check = false;
    bool quiet = false;
};

void usage() {
    println("usage: plato-cook [--root DIR] [--out DIR] [--force] [--check] [--quiet]");
}

std::string size_text(usize bytes) {
    if (bytes >= 1024 * 1024) {
        return std::format("{:.1f} MiB", static_cast<f64>(bytes) / (1024.0 * 1024.0));
    }
    return std::format("{:.1f} KiB", static_cast<f64>(bytes) / 1024.0);
}

void print_report(const cook::CookReport& report, bool quiet) {
    if (report.status == cook::CookStatus::Failed) {
        eprintln("  {:<28} failed: {}", report.name, report.error ? report.error->message : "?");
        return;
    }
    if (report.status != cook::CookStatus::Cooked) {
        if (!quiet) {
            println("  {:<28} {}", report.name, cook::to_string(report.status));
        }
        return;
    }
    if (report.cooked_texture) {
        const cook::CookedTexture& cooked = *report.cooked_texture;
        println("  {:<28} cooked: {} x {} in {} sizes, {}, {:.1f} ms", report.name, cooked.width,
                cooked.height, cooked.levels, size_text(report.file_bytes),
                report.seconds * 1000.0);
        return;
    }
    const cook::CookedMesh& cooked = *report.cooked;
    const std::vector<geometry::MeshLevel>& levels = cooked.detail.levels;
    const usize raw = cooked.mesh.vertices.size() * sizeof(geometry::Vertex) +
                      cooked.mesh.indices.size() * sizeof(u32);
    println("  {:<28} cooked: {} triangles, {} vertices ({} welded), ACMR {:.2f} -> {:.2f}, "
            "{} ({} raw), {:.1f} ms",
            report.name, levels.empty() ? 0 : levels.front().index_count / 3,
            cooked.mesh.vertices.size(),
            cooked.optimize.vertices_before - cooked.optimize.vertices_after,
            cooked.optimize.acmr_before, cooked.optimize.acmr_after, size_text(report.file_bytes),
            size_text(raw), report.seconds * 1000.0);
    if (levels.size() > 1) {
        std::string text;
        for (const geometry::MeshLevel& level : std::span(levels).subspan(1)) {
            text += std::format("{}{} ({:.3g} m)", text.empty() ? "" : ", ", level.index_count / 3,
                                level.error);
        }
        println("  {:<28}   coarser: {}", "", text);
    }
    if (!cooked.rig.empty()) {
        println("  {:<28}   {} joints, {} animations", "", cooked.rig.skeleton.joints.size(),
                cooked.rig.clips.size());
    }
    if (cooked.simplify.triangles_after != cooked.simplify.triangles_before) {
        println("  {:<28}   simplified {} -> {} triangles (error {:.4f})", "",
                cooked.simplify.triangles_before, cooked.simplify.triangles_after,
                cooked.simplify.error);
    }
}

} // namespace

int main(int argc, char** argv) {
    const std::span<char*> args(argv, static_cast<usize>(argc));
    Options options;
    for (usize i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--root" && has_value) {
            options.root = args[++i];
        } else if (arg == "--out" && has_value) {
            options.out = args[++i];
        } else if (arg == "--force") {
            options.force = true;
        } else if (arg == "--check") {
            options.check = true;
        } else if (arg == "--quiet") {
            options.quiet = true;
        } else if (arg == "--help" || arg == "-h") {
            usage();
            return EXIT_SUCCESS;
        } else {
            eprintln("plato-cook: unknown argument '{}'", arg);
            usage();
            return EXIT_FAILURE;
        }
    }
    const std::filesystem::path bin = executable_directory();
    if (options.root.empty()) {
        options.root = assets::find_asset_root(bin, true);
    }
    if (options.out.empty()) {
        options.out = bin / "cooked";
    }

    reflect::TypeRegistry types;
    for (const auto& registered :
         {geometry::register_types(types), texture::register_types(types)}) {
        if (!registered) {
            eprintln("plato-cook: {}", registered.error().message);
            return EXIT_FAILURE;
        }
    }
    JobSystem jobs({.worker_threads = 1});
    auto registry = assets::AssetRegistry::create(
        {.types = &types, .jobs = &jobs, .root = options.root, .hot_reload = false});
    if (!registry) {
        eprintln("plato-cook: {}", registry.error().message);
        return EXIT_FAILURE;
    }
    if (!options.quiet) {
        println("Cooking {} into {}", options.root.string(), options.out.string());
    }
    const std::vector<cook::CookReport> reports = cook::cook_assets(
        *registry, {.out = options.out, .force = options.force, .check_only = options.check});

    usize cooked = 0;
    usize current = 0;
    usize stale = 0;
    usize failed = 0;
    for (const cook::CookReport& report : reports) {
        print_report(report, options.quiet);
        switch (report.status) {
        case cook::CookStatus::Cooked: ++cooked; break;
        case cook::CookStatus::UpToDate: ++current; break;
        case cook::CookStatus::Stale: ++stale; break;
        case cook::CookStatus::Failed: ++failed; break;
        }
    }
    if (!options.quiet || cooked + failed + stale > 0) {
        println("{} assets: {} cooked, {} up to date{}{}", reports.size(), cooked, current,
                stale > 0 ? std::format(", {} stale", stale) : "",
                failed > 0 ? std::format(", {} failed", failed) : "");
    }
    return failed > 0 || stale > 0 ? EXIT_FAILURE : EXIT_SUCCESS;
}
