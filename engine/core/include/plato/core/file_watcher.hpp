// FileWatcher: notices files that changed on disk, by polling modification times.
//
// Polling is portable and plenty for hot reload of a few hundred files: call poll()
// a few times a second.
//
// A change is reported once the file has *settled*: its stamp must be the same on two
// polls in a row. Editors often save in several steps (truncate, write, rename), and
// reloading a half-written file would only produce a confusing error. The cost is one
// poll interval of extra latency.
#pragma once

#include <plato/core/types.hpp>

#include <compare>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace plato {

/// When a file was last written, and its size. Only compare stamps with each other:
/// the time's unit and epoch are the platform's.
///
/// std::filesystem::last_write_time is not used because with MinGW's libstdc++ it has
/// one-second resolution: two saves within a second would look like one.
struct FileStamp {
    u64 modified = 0; ///< 100 ns ticks on Windows, nanoseconds elsewhere.
    u64 size = 0;
    auto operator<=>(const FileStamp&) const = default;
};

/// The file's stamp, or nothing if it does not exist (or is a directory).
[[nodiscard]] std::optional<FileStamp> file_stamp(const std::filesystem::path& file);

class FileWatcher {
public:
    /// Watch one file. Its current state is the baseline (not reported).
    void watch_file(const std::filesystem::path& file);
    /// Watch every file in `directory` (recursively) whose extension is `extension`
    /// (".slang"), including files created later.
    void watch_directory(const std::filesystem::path& directory, std::string extension);

    /// Files that changed (or appeared) and have settled since the last poll.
    [[nodiscard]] std::vector<std::filesystem::path> poll();

    [[nodiscard]] std::size_t watched_count() const noexcept { return files_.size(); }

private:
    struct Directory {
        std::filesystem::path path;
        std::string extension;
    };
    struct State {
        FileStamp seen;            ///< On the latest poll.
        FileStamp reported;        ///< When last reported (or the baseline).
        bool ever_reported = true; ///< False for files found after watching began.
    };

    void scan(std::vector<std::filesystem::path>& out) const;

    std::vector<std::filesystem::path> explicit_files_;
    std::vector<Directory> directories_;
    std::map<std::filesystem::path, State> files_;
};

} // namespace plato
