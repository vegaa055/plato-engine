// The asset registry: the index, handles and their counts, background loads, errors,
// migrations, and hot reload, on real files in a temporary folder.
#include <plato/assets/asset_registry.hpp>
#include <plato/core/file.hpp>
#include <plato/core/file_watcher.hpp>
#include <plato/core/jobs.hpp>
#include <plato/reflect/registry.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <format>
#include <string>
#include <thread>

using namespace plato;
using namespace plato::assets;
using namespace plato::literals;
namespace fs = std::filesystem;

// Named, not anonymous: glaze cannot name the members of an unnamed namespace's types on MSVC.
namespace assets_tests {

/// Version 2: version 1 called "thrust" "force".
struct EngineDef {
    f64 thrust = 100.0;
    std::string label = "main";

    [[nodiscard]] Result<> validate() const {
        if (!(thrust >= 0.0)) {
            return fail(ErrorCode::InvalidData, "thrust must not be negative");
        }
        return {};
    }
};

struct HullDef {
    f64 mass = 1.0;
};

struct Unregistered {
    int x = 0;
};

Result<> engine_v1_to_v2(reflect::Json& document) {
    reflect::rename_field(document, "force", "thrust");
    return {};
}

reflect::TypeRegistry make_types() {
    reflect::TypeRegistry types;
    REQUIRE(types.add<EngineDef>("test.EngineDef", 2));
    REQUIRE(types.add_migration<EngineDef>(1, engine_v1_to_v2));
    REQUIRE(types.add<HullDef>("test.HullDef"));
    return types;
}

std::string engine_file(std::string_view id, f64 thrust) {
    return std::format(R"({{"$type": "test.EngineDef@2", "$id": "{}", "thrust": {}}})", id, thrust);
}

class TempDir {
public:
    TempDir()
        : path_(fs::temp_directory_path() / std::format("plato-assets-{}", Uuid::generate())) {
        fs::create_directories(path_);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir() {
        std::error_code error;
        fs::remove_all(path_, error);
    }

    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

    void write(const fs::path& relative, std::string_view text) const {
        const fs::path file = path_ / relative;
        fs::create_directories(file.parent_path());
        REQUIRE(files::write_text(file, text));
    }

    /// Rewrites a file so that its stamp surely changes (file times can be coarse).
    void rewrite(const fs::path& relative, std::string_view text) const {
        const auto before = file_stamp(path_ / relative);
        write(relative, text);
        for (int tries = 0; tries < 200 && file_stamp(path_ / relative) == before; ++tries) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            write(relative, text);
        }
        REQUIRE(file_stamp(path_ / relative) != before);
    }

private:
    fs::path path_;
};

/// Shared by the tests' registries (made, like them, on the main thread).
JobSystem& shared_jobs() {
    static JobSystem jobs({.worker_threads = 1});
    return jobs;
}

AssetRegistry make_registry(const reflect::TypeRegistry& types, const TempDir& dir,
                            bool hot_reload = false, JobSystem* jobs = nullptr) {
    auto registry = AssetRegistry::create({.types = &types,
                                           .jobs = jobs != nullptr ? jobs : &shared_jobs(),
                                           .root = dir.path(),
                                           .hot_reload = hot_reload,
                                           .poll_interval_seconds = 1e9}); // tests poll
    REQUIRE(registry);
    return std::move(*registry);
}

/// The handle's error message, or "" (a function, so no test dereferences a pointer
/// the compiler cannot prove non-null).
template <class T>
std::string error_message(const AssetHandle<T>& handle) {
    const Error* error = handle.error();
    return error != nullptr ? error->message : std::string{};
}

/// Checks files until `expected` reloads are queued (a change is seen on one check and
/// queued on the next, once settled), then finishes them.
std::vector<AssetEvent> reload(AssetRegistry& registry, usize expected = 1) {
    usize queued = 0;
    for (int check = 0; check < 3 && queued < expected; ++check) {
        queued += registry.check_files();
    }
    CHECK(queued == expected);
    registry.wait_idle();
    return registry.update();
}

} // namespace assets_tests

using namespace assets_tests;

TEST_CASE("asset names") {
    for (const char* good : {"sandbox.ship", "a", "body.earth-2", "mat.earth_lowpoly", "A.b.C"}) {
        CHECK(valid_asset_name(good));
    }
    for (const char* bad : {"", ".a", "a.", "a..b", "a b", "a/b", "a@1", "a$"}) {
        CHECK_FALSE(valid_asset_name(bad));
    }
}

TEST_CASE("the index finds assets by $id and reports problems") {
    const reflect::TypeRegistry types = make_types();
    const TempDir dir;
    dir.write("engines/main.def.json", engine_file("engine.main", 100.0));
    dir.write("hull.def.json", R"({"$type": "test.HullDef@1", "$id": "hull.small", "mass": 5})");
    dir.write("z/again.def.json", engine_file("engine.main", 1.0)); // a second engine.main
    dir.write("no_id.json", R"({"$type": "test.HullDef@1"})");
    dir.write("broken.json", R"({"$type": "test.HullDef@1", )");
    dir.write("bad_name.json", R"({"$type": "test.HullDef@1", "$id": "a..b"})");
    dir.write("readme.txt", "not an asset");

    const AssetRegistry registry = make_registry(types, dir);
    CHECK(registry.root() == dir.path().lexically_normal());
    const AssetInfo* engine = registry.find("engine.main"_id);
    REQUIRE(engine != nullptr);
    CHECK(engine->name == "engine.main");
    CHECK(engine->type == "test.EngineDef");
    CHECK(engine->path.filename() == "main.def.json"); // the first, in path order
    CHECK(registry.find("hull.small"_id)->type == "test.HullDef");
    CHECK(registry.find("nothing"_id) == nullptr);

    const auto all = registry.assets();
    REQUIRE(all.size() == 2);
    CHECK(all[0]->name == "engine.main");
    CHECK(all[1]->name == "hull.small");

    REQUIRE(registry.issues().size() == 4);
    std::string issues;
    for (const Error& issue : registry.issues()) {
        issues += issue.message + "\n";
    }
    CAPTURE(issues);
    CHECK(issues.find("'engine.main' is in two files, engines/main.def.json and "
                      "z/again.def.json; using the first") != std::string::npos);
    CHECK(issues.find("no_id.json: no \"$id\"") != std::string::npos);
    CHECK(issues.find("broken.json: not valid JSON") != std::string::npos);
    CHECK(issues.find("bad_name.json: invalid \"$id\" 'a..b'") != std::string::npos);
    CHECK(registry.stats().indexed == 2);
}

TEST_CASE("handles share one copy, which goes with the last handle") {
    const reflect::TypeRegistry types = make_types();
    const TempDir dir;
    dir.write("engine.def.json", engine_file("engine.main", 150.0));
    AssetRegistry registry = make_registry(types, dir);

    auto first = registry.load_now<EngineDef>("engine.main");
    REQUIRE(first);
    CHECK(first->ready());
    CHECK(first->state() == AssetState::Ready);
    CHECK(first->version() == 1);
    CHECK(first->name() == "engine.main");
    CHECK(first->id() == "engine.main"_id);
    CHECK((*first)->thrust == 150.0);
    CHECK((*first)->label == "main");
    CHECK(first->error() == nullptr);

    auto second = registry.load<EngineDef>("engine.main"_id); // already loaded: no new load
    REQUIRE(second);
    CHECK(*second == *first);
    CHECK(second->get() == first->get());
    CHECK(registry.use_count("engine.main"_id) == 2);
    CHECK(registry.stats().live == 1);
    CHECK(registry.stats().loads == 1);

    {
        const AssetHandle<EngineDef> copy = *first; // NOLINT: copied to count it
        CHECK(registry.use_count("engine.main"_id) == 3);
    }
    CHECK(registry.use_count("engine.main"_id) == 2);

    first = AssetHandle<EngineDef>{};
    second = AssetHandle<EngineDef>{};
    CHECK(registry.use_count("engine.main"_id) == 0);
    CHECK(registry.stats().live == 0);

    const auto again = registry.load_now<EngineDef>("engine.main");
    REQUIRE(again);
    CHECK(again->version() == 1); // a fresh load
    CHECK(registry.stats().loads == 2);

    const AssetHandle<EngineDef> none;
    CHECK_FALSE(none.valid());
    CHECK_FALSE(none.ready());
    CHECK(none.get() == nullptr);
    CHECK(none.version() == 0);
    CHECK(none.state() == AssetState::Loading);
}

TEST_CASE("load() works in the background; update() publishes") {
    const reflect::TypeRegistry types = make_types();
    const TempDir dir;
    dir.write("engine.def.json", engine_file("engine.main", 75.0));
    dir.write("hull.def.json", R"({"$type": "test.HullDef@1", "$id": "hull.small", "mass": 5})");
    AssetRegistry registry = make_registry(types, dir);

    auto engine = registry.load<EngineDef>("engine.main");
    auto hull = registry.load<HullDef>("hull.small");
    REQUIRE(engine);
    REQUIRE(hull);
    CHECK(engine->state() == AssetState::Loading);
    registry.wait_idle();
    CHECK(engine->state() == AssetState::Loading); // finished, but not yet published
    CHECK(registry.stats().loading == 2);

    const auto events = registry.update();
    REQUIRE(events.size() == 2);
    for (const AssetEvent& event : events) {
        CHECK(event.kind == AssetEventKind::Loaded);
        CHECK(event.version == 1);
        CHECK_FALSE(event.error);
    }
    CHECK(engine->ready());
    CHECK((*engine)->thrust == 75.0);
    CHECK((*hull)->mass == 5.0);
    CHECK(registry.stats().loading == 0);
    CHECK(registry.update().empty());
}

TEST_CASE("loading errors") {
    const reflect::TypeRegistry types = make_types();
    const TempDir dir;
    dir.write("engine.def.json", engine_file("engine.main", 75.0));
    dir.write("bad.def.json", engine_file("engine.bad", -5.0));
    AssetRegistry registry = make_registry(types, dir);

    SUBCASE("refused at once") {
        const auto unknown = registry.load<EngineDef>("engine.none");
        REQUIRE_FALSE(unknown);
        CHECK(unknown.error().code == ErrorCode::NotFound);
        CHECK(unknown.error().message.find("no asset named 'engine.none'") != std::string::npos);
        CHECK_FALSE(registry.load<EngineDef>("engine.none"_id));

        const auto wrong = registry.load<HullDef>("engine.main");
        REQUIRE_FALSE(wrong);
        CHECK(wrong.error().message == "engine.main is a test.EngineDef, not a test.HullDef");

        const auto unregistered = registry.load<Unregistered>("engine.main");
        REQUIRE_FALSE(unregistered);
        CHECK(unregistered.error().code == ErrorCode::NotFound);
    }
    SUBCASE("load_now returns the file's error") {
        const auto bad = registry.load_now<EngineDef>("engine.bad");
        REQUIRE_FALSE(bad);
        CHECK(bad.error().message ==
              "engine.bad (bad.def.json): test.EngineDef: thrust must not be negative");
        CHECK(registry.stats().failures == 1);
    }
    SUBCASE("a background load fails into its handle, and load() retries") {
        auto bad = registry.load<EngineDef>("engine.bad");
        REQUIRE(bad);
        registry.wait_idle();
        const auto events = registry.update();
        REQUIRE(events.size() == 1);
        CHECK(events[0].kind == AssetEventKind::Failed);
        CHECK(bad->state() == AssetState::Failed);
        CHECK_FALSE(bad->ready());
        REQUIRE(bad->error() != nullptr);
        CHECK(error_message(*bad).find("thrust must not be negative") != std::string::npos);

        dir.write("bad.def.json", engine_file("engine.bad", 5.0));
        const auto retry = registry.load<EngineDef>("engine.bad");
        REQUIRE(retry);
        CHECK(*retry == *bad);
        registry.wait_idle();
        static_cast<void>(registry.update());
        CHECK(bad->ready());
        CHECK((*bad)->thrust == 5.0);
        CHECK(bad->error() == nullptr);
    }
}

TEST_CASE("old files are migrated as they load") {
    const reflect::TypeRegistry types = make_types();
    const TempDir dir;
    dir.write("old.def.json", R"({"$type": "test.EngineDef@1", "$id": "engine.old", "force": 9})");
    AssetRegistry registry = make_registry(types, dir);
    const auto engine = registry.load_now<EngineDef>("engine.old");
    REQUIRE(engine);
    CHECK((*engine)->thrust == 9.0);
}

TEST_CASE("hot reload") {
    const reflect::TypeRegistry types = make_types();
    const TempDir dir;
    dir.write("engine.def.json", engine_file("engine.main", 100.0));
    dir.write("hull.def.json", R"({"$type": "test.HullDef@1", "$id": "hull.small", "mass": 5})");
    AssetRegistry registry = make_registry(types, dir, true);
    CHECK(registry.hot_reload());

    auto engine = registry.load_now<EngineDef>("engine.main");
    REQUIRE(engine);
    const std::shared_ptr<const EngineDef> pinned = engine->pin();
    CHECK(registry.check_files() == 0); // nothing changed

    // An edit: every handle sees the new data, and the version goes up.
    dir.rewrite("engine.def.json", engine_file("engine.main", 250.0));
    auto events = reload(registry);
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == AssetEventKind::Reloaded);
    CHECK(events[0].version == 2);
    CHECK(engine->version() == 2);
    CHECK((*engine)->thrust == 250.0);
    CHECK(pinned->thrust == 100.0); // a pinned version lives on
    CHECK(registry.stats().reloads == 1);

    // A broken edit keeps the last good data, and says why.
    dir.rewrite("engine.def.json", R"({"$type": "test.EngineDef@2", "$id": "engine.main", )");
    events = reload(registry);
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == AssetEventKind::Failed);
    CHECK(engine->ready());
    CHECK(engine->version() == 2);
    CHECK((*engine)->thrust == 250.0);
    REQUIRE(engine->error() != nullptr);
    CHECK(error_message(*engine).find("engine.main (engine.def.json): not valid JSON") !=
          std::string::npos);

    // So does a value the type refuses.
    dir.rewrite("engine.def.json", engine_file("engine.main", -1.0));
    events = reload(registry);
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == AssetEventKind::Failed);
    CHECK((*engine)->thrust == 250.0);

    // Fixed: back to normal.
    dir.rewrite("engine.def.json", engine_file("engine.main", 300.0));
    events = reload(registry);
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == AssetEventKind::Reloaded);
    CHECK(engine->version() == 3);
    CHECK((*engine)->thrust == 300.0);
    CHECK(engine->error() == nullptr);

    SUBCASE("files of assets nobody holds are not reloaded") {
        dir.rewrite("hull.def.json",
                    R"({"$type": "test.HullDef@1", "$id": "hull.small", "mass": 7})");
        CHECK(registry.check_files() == 0);
        CHECK(registry.check_files() == 0);
        const auto hull = registry.load_now<HullDef>("hull.small");
        REQUIRE(hull);
        CHECK((*hull)->mass == 7.0);
    }
    SUBCASE("new files join the index") {
        dir.write("more/booster.def.json", engine_file("engine.booster", 900.0));
        static_cast<void>(registry.check_files());
        static_cast<void>(registry.check_files());
        REQUIRE(registry.find("engine.booster"_id) != nullptr);
        const auto booster = registry.load_now<EngineDef>("engine.booster");
        REQUIRE(booster);
        CHECK((*booster)->thrust == 900.0);
    }
    SUBCASE("a file whose $id changes moves in the index") {
        dir.rewrite("engine.def.json", engine_file("engine.renamed", 5.0));
        CHECK(registry.check_files() == 0);
        CHECK(registry.check_files() == 0); // the old asset is not reloaded from it
        CHECK(registry.find("engine.main"_id) == nullptr);
        REQUIRE(registry.find("engine.renamed"_id) != nullptr);
        CHECK((*engine)->thrust == 300.0);   // keeps its data...
        REQUIRE(engine->error() != nullptr); // ...and says why it will not change
        CHECK(error_message(*engine).find("now holds 'engine.renamed'") != std::string::npos);
    }
    SUBCASE("without hot reload, files are not checked") {
        AssetRegistry cold = make_registry(types, dir, false);
        dir.rewrite("engine.def.json", engine_file("engine.main", 1.0));
        CHECK(cold.check_files() == 0);
        CHECK(cold.check_files() == 0);
    }
}

TEST_CASE("many loads on several threads") {
    const reflect::TypeRegistry types = make_types();
    const TempDir dir;
    constexpr int count = 64;
    for (int i = 0; i < count; ++i) {
        dir.write(std::format("engines/e{}.def.json", i),
                  engine_file(std::format("engine.e{}", i), static_cast<f64>(i)));
    }
    JobSystem jobs({.worker_threads = 4});
    AssetRegistry registry = make_registry(types, dir, false, &jobs);
    std::vector<AssetHandle<EngineDef>> handles;
    for (int i = 0; i < count; ++i) {
        auto handle = registry.load<EngineDef>(std::format("engine.e{}", i));
        REQUIRE(handle);
        handles.push_back(std::move(*handle));
    }
    registry.wait_idle();
    CHECK(registry.update().size() == count);
    for (int i = 0; i < count; ++i) {
        REQUIRE(handles[static_cast<usize>(i)].ready());
        CHECK(handles[static_cast<usize>(i)]->thrust == static_cast<f64>(i));
    }
    CHECK(registry.stats().loads == count);

    // Dropping handles while their loads are in flight is safe: the results are dropped.
    for (int i = 0; i < count; ++i) {
        handles[static_cast<usize>(i)] = {};
    }
    for (int i = 0; i < count; ++i) {
        static_cast<void>(registry.load<EngineDef>(std::format("engine.e{}", i))); // dropped
    }
    registry.wait_idle();
    CHECK(registry.update().empty());
    CHECK(registry.stats().live == 0);
}

TEST_CASE("Destroying the registry waits for its loads") {
    const reflect::TypeRegistry types = make_types();
    const TempDir dir;
    for (int i = 0; i < 32; ++i) {
        dir.write(std::format("engines/e{}.def.json", i),
                  engine_file(std::format("engine.e{}", i), static_cast<f64>(i)));
    }
    JobSystem jobs({.worker_threads = 2});
    {
        AssetRegistry registry = make_registry(types, dir, false, &jobs);
        for (int i = 0; i < 32; ++i) {
            static_cast<void>(registry.load<EngineDef>(std::format("engine.e{}", i)));
        }
    } // loads still queued or running: they finish (or skip) before the registry goes
    jobs.wait_all();
    AssetRegistry again = make_registry(types, dir, false, &jobs);
    auto handle = again.load_now<EngineDef>("engine.e7");
    REQUIRE(handle);
    CHECK((*handle)->thrust == 7.0);
}

TEST_CASE("Editors change a copy, publish it with replace() and write it with save()") {
    const reflect::TypeRegistry types = make_types();
    const TempDir dir;
    dir.write("engines/main.def.json", engine_file("engine.main", 100.0));
    dir.write("hull.def.json", R"({"$type": "test.HullDef@1", "$id": "hull", "mass": 5})");
    AssetRegistry registry = make_registry(types, dir);
    const AssetId main("engine.main");

    // Nothing is listed, copied or replaced before somebody holds it.
    CHECK(registry.loaded().empty());
    CHECK(registry.copy(main).error().code == ErrorCode::NotFound);
    auto engine = registry.load_now<EngineDef>(main);
    REQUIRE(engine);
    const auto loaded = registry.loaded();
    REQUIRE(loaded.size() == 1);
    CHECK(loaded[0].info->name == "engine.main");
    CHECK(loaded[0].type == types.find<EngineDef>());
    CHECK(loaded[0].version == 1);

    // A copy is the editor's own: changing it changes nothing shared.
    auto copy = registry.copy(main);
    REQUIRE(copy);
    auto* edited = static_cast<EngineDef*>(copy->get());
    edited->thrust = 250.0;
    edited->label = "edited";
    CHECK((*engine)->thrust == 100.0);

    // An invalid value is refused at once.
    auto invalid = std::make_shared<EngineDef>(EngineDef{.thrust = -1.0, .label = ""});
    CHECK(registry.replace(main, invalid).error().code == ErrorCode::InvalidData);
    CHECK(registry.save(main, invalid.get()).error().code == ErrorCode::InvalidData);

    // replace() publishes at the next update(), like a reload.
    REQUIRE(registry.replace(main, std::move(*copy)));
    CHECK((*engine)->thrust == 100.0);
    const auto events = registry.update();
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == AssetEventKind::Reloaded);
    CHECK(engine->version() == 2);
    CHECK((*engine)->thrust == 250.0);
    CHECK((*engine)->label == "edited");

    // save() writes the current data, at the current version, with its "$id".
    REQUIRE(registry.save(main));
    const std::string text = files::read_text(dir.path() / "engines/main.def.json").value();
    CHECK(text.contains(R"("$type": "test.EngineDef@2")"));
    CHECK(text.contains(R"("$id": "engine.main")"));
    // Read back by a fresh registry, it is what was saved.
    AssetRegistry fresh = make_registry(types, dir);
    auto reread = fresh.load_now<EngineDef>(main);
    REQUIRE(reread);
    CHECK((*reread)->thrust == 250.0);
    CHECK((*reread)->label == "edited");

    // save() with data writes that instead, leaving the live asset alone.
    const EngineDef other{.thrust = 7.0, .label = "other"};
    REQUIRE(registry.save(main, &other));
    CHECK((*engine)->thrust == 250.0);
    AssetRegistry third = make_registry(types, dir);
    auto saved_other = third.load_now<EngineDef>(main);
    REQUIRE(saved_other);
    CHECK((*saved_other)->thrust == 7.0);
}

TEST_CASE("find_asset_root prefers the sources only when asked and present") {
    const TempDir bin;
    const TempDir sources;
    CHECK(find_asset_root(bin.path(), true) == bin.path() / "assets"); // no assets.source
    bin.write("assets.source", sources.path().string() + "\n");
    CHECK(find_asset_root(bin.path(), true) == sources.path());
    CHECK(find_asset_root(bin.path(), false) == bin.path() / "assets");
    bin.write("assets.source", (sources.path() / "missing").string());
    CHECK(find_asset_root(bin.path(), true) == bin.path() / "assets");
}

TEST_CASE("create() refuses a missing folder, no types or no job system") {
    const reflect::TypeRegistry types = make_types();
    const TempDir dir;
    JobSystem& jobs = shared_jobs();
    CHECK(AssetRegistry::create({.types = &types, .jobs = &jobs, .root = dir.path() / "missing"})
              .error()
              .code == ErrorCode::NotFound);
    CHECK(
        AssetRegistry::create({.types = nullptr, .jobs = &jobs, .root = dir.path()}).error().code ==
        ErrorCode::InvalidArgument);
    CHECK(AssetRegistry::create({.types = &types, .jobs = nullptr, .root = dir.path()})
              .error()
              .code == ErrorCode::InvalidArgument);
}
