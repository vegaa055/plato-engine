#include <plato/core/file_watcher.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>

using namespace plato;
namespace fs = std::filesystem;

namespace {

/// A fresh directory, removed at the end of the test.
struct TempDir {
    fs::path path;
    TempDir() {
        std::random_device random;
        path = fs::temp_directory_path() / ("plato_watch_" + std::to_string(random()));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;
};

/// Modification times are set explicitly, so the tests never depend on the clock or
/// on the filesystem's timestamp resolution.
const fs::file_time_type base_time = fs::file_time_type::clock::now() - std::chrono::hours(1);

void write(const fs::path& file, int seconds) {
    std::ofstream(file) << "contents " << seconds;
    fs::last_write_time(file, base_time + std::chrono::seconds(seconds));
}

void retime(const fs::path& file, int seconds) {
    fs::last_write_time(file, base_time + std::chrono::seconds(seconds));
}

} // namespace

TEST_CASE("a change is reported once, after it settles") {
    const TempDir dir;
    const fs::path shader = dir.path / "a.slang";
    write(shader, 0);

    FileWatcher watcher;
    watcher.watch_directory(dir.path, ".slang");
    CHECK(watcher.watched_count() == 1);
    CHECK(watcher.poll().empty()); // the starting state is not a change

    retime(shader, 10);
    CHECK(watcher.poll().empty()); // seen once: may still be mid-save
    const auto changed = watcher.poll();
    REQUIRE(changed.size() == 1);
    CHECK(changed[0].filename() == "a.slang");
    CHECK(watcher.poll().empty()); // reported once

    // A file that keeps changing is reported only once it holds still.
    retime(shader, 20);
    CHECK(watcher.poll().empty());
    retime(shader, 30);
    CHECK(watcher.poll().empty());
    CHECK(watcher.poll().size() == 1);
}

TEST_CASE("new and re-created files are reported; other extensions are not") {
    const TempDir dir;
    write(dir.path / "a.slang", 0);
    write(dir.path / "notes.txt", 0);
    fs::create_directories(dir.path / "lib");

    FileWatcher watcher;
    watcher.watch_directory(dir.path, ".slang");
    CHECK(watcher.poll().empty());

    write(dir.path / "lib" / "b.slang", 5); // in a subfolder
    write(dir.path / "notes.txt", 5);
    CHECK(watcher.poll().empty());
    const auto created = watcher.poll();
    REQUIRE(created.size() == 1);
    CHECK(created[0].filename() == "b.slang");

    fs::remove(dir.path / "a.slang");
    CHECK(watcher.poll().empty());
    write(dir.path / "a.slang", 0); // same time as before, but a new file
    CHECK(watcher.poll().empty());
    const auto recreated = watcher.poll();
    REQUIRE(recreated.size() == 1);
    CHECK(recreated[0].filename() == "a.slang");
}

TEST_CASE("single files can be watched anywhere") {
    const TempDir dir;
    const fs::path config = dir.path / "settings.cfg";
    write(config, 0);

    FileWatcher watcher;
    watcher.watch_file(config);
    CHECK(watcher.poll().empty());
    retime(config, 1);
    CHECK(watcher.poll().empty());
    CHECK(watcher.poll().size() == 1);

    // A missing file is fine: it is reported once it appears.
    FileWatcher later;
    later.watch_file(dir.path / "missing.cfg");
    CHECK(later.poll().empty());
    write(dir.path / "missing.cfg", 0);
    CHECK(later.poll().empty());
    CHECK(later.poll().size() == 1);
}

TEST_CASE("two quick saves of the same size are both seen") {
    // Regression: std::filesystem::last_write_time has one-second resolution with
    // MinGW, so a second save within the same second used to go unnoticed. (Saves are
    // 50 ms apart: the file system's clock ticks every ~15 ms, and no editor saves
    // faster than that.)
    const TempDir dir;
    const fs::path file = dir.path / "quick.slang";
    std::ofstream(file) << "version 1";

    FileWatcher watcher;
    watcher.watch_file(file);
    CHECK(watcher.poll().empty());

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::ofstream(file) << "version 2"; // same size, well within the same second
    CHECK(watcher.poll().empty());
    CHECK(watcher.poll().size() == 1);

    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    std::ofstream(file) << "version 3";
    CHECK(watcher.poll().empty());
    CHECK(watcher.poll().size() == 1);

    const auto stamp = file_stamp(file);
    REQUIRE(stamp.has_value());
    CHECK(stamp->size == 9);
    CHECK_FALSE(file_stamp(dir.path / "missing").has_value());
    CHECK_FALSE(file_stamp(dir.path).has_value()); // directories have no stamp
}
