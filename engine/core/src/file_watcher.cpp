#include <plato/core/file_watcher.hpp>
#include <plato/core/platform.hpp>

#include <algorithm>
#include <system_error>
#include <utility>

#if defined(PLATO_PLATFORM_WINDOWS)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace plato {
namespace fs = std::filesystem;

std::optional<FileStamp> file_stamp(const fs::path& file) {
#if defined(PLATO_PLATFORM_WINDOWS)
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data) == 0 ||
        (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return std::nullopt;
    }
    const auto join = [](DWORD high, DWORD low) {
        return (static_cast<u64>(high) << 32U) | static_cast<u64>(low);
    };
    return FileStamp{
        .modified = join(data.ftLastWriteTime.dwHighDateTime, data.ftLastWriteTime.dwLowDateTime),
        .size = join(data.nFileSizeHigh, data.nFileSizeLow)};
#else
    std::error_code error;
    const auto time = fs::last_write_time(file, error);
    if (error) {
        return std::nullopt;
    }
    const auto size = fs::file_size(file, error);
    if (error) {
        return std::nullopt;
    }
    return FileStamp{.modified = static_cast<u64>(time.time_since_epoch().count()), .size = size};
#endif
}

void FileWatcher::watch_file(const fs::path& file) {
    explicit_files_.push_back(file);
    if (const auto stamp = file_stamp(file)) {
        files_[file] = {.seen = *stamp, .reported = *stamp, .ever_reported = true};
    }
}

void FileWatcher::watch_directory(const fs::path& directory, std::string extension) {
    directories_.push_back({.path = directory, .extension = std::move(extension)});
    std::vector<fs::path> found;
    scan(found);
    for (const fs::path& file : found) {
        if (files_.contains(file)) {
            continue;
        }
        if (const auto stamp = file_stamp(file)) {
            files_[file] = {.seen = *stamp, .reported = *stamp, .ever_reported = true};
        }
    }
}

void FileWatcher::scan(std::vector<fs::path>& out) const {
    out = explicit_files_;
    for (const Directory& directory : directories_) {
        std::error_code error;
        for (auto it = fs::recursive_directory_iterator(directory.path, error);
             !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
            if (it->is_regular_file(error) && it->path().extension() == directory.extension) {
                out.push_back(it->path());
            }
        }
    }
}

std::vector<fs::path> FileWatcher::poll() {
    std::vector<fs::path> present;
    scan(present);

    std::vector<fs::path> settled;
    for (const fs::path& file : present) {
        const auto stamp = file_stamp(file);
        if (!stamp) {
            continue; // deleted or mid-save: look again next poll
        }
        const FileStamp time = *stamp;
        auto [it, inserted] =
            files_.try_emplace(file, State{.seen = time, .reported = {}, .ever_reported = false});
        State& state = it->second;
        if (inserted) {
            continue; // new file: report once it has settled
        }
        if (time != state.seen) {
            state.seen = time; // still changing
            continue;
        }
        if (!state.ever_reported || state.seen != state.reported) {
            state.reported = state.seen;
            state.ever_reported = true;
            settled.push_back(file);
        }
    }

    // Forget files that disappeared, so a re-created file counts as new.
    std::erase_if(files_, [&](const auto& entry) {
        return std::ranges::find(present, entry.first) == present.end();
    });
    return settled;
}

} // namespace plato
