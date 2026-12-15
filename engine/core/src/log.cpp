#include <plato/core/log.hpp>
#include <plato/core/platform.hpp>

#include <atomic>
#include <cstdio>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#if defined(PLATO_PLATFORM_WINDOWS)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace plato::log {
namespace {

#if defined(NDEBUG)
constexpr Level default_level = Level::Info;
#else
constexpr Level default_level = Level::Debug;
#endif

struct State {
    std::mutex mutex;
    std::vector<std::pair<SinkId, Sink>> sinks;
    SinkId next_id = 1;
    std::atomic<Level> level{default_level};
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
};

State& state() {
    static State instance;
    return instance;
}

std::string_view file_name_only(std::string_view path) noexcept {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

bool stderr_is_terminal() noexcept {
#if defined(PLATO_PLATFORM_WINDOWS)
    return _isatty(_fileno(stderr)) != 0;
#else
    return isatty(fileno(stderr)) != 0;
#endif
}

void enable_terminal_colors() noexcept {
#if defined(PLATO_PLATFORM_WINDOWS)
    HANDLE handle = GetStdHandle(STD_ERROR_HANDLE);
    DWORD mode = 0;
    if (GetConsoleMode(handle, &mode) != 0) {
        SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    }
    SetConsoleOutputCP(CP_UTF8);
#endif
}

std::string_view color_for(Level level) noexcept {
    switch (level) {
    case Level::Trace: return "\x1b[90m";
    case Level::Debug: return "\x1b[36m";
    case Level::Info: return "\x1b[32m";
    case Level::Warn: return "\x1b[33m";
    case Level::Error: return "\x1b[31m";
    case Level::Fatal: return "\x1b[1;97;41m";
    case Level::Off: return "";
    }
    return "";
}

void write_stderr(std::string_view text) noexcept {
    std::fwrite(text.data(), 1, text.size(), stderr);
}

} // namespace

std::string_view to_string(Level level) noexcept {
    switch (level) {
    case Level::Trace: return "trace";
    case Level::Debug: return "debug";
    case Level::Info: return "info";
    case Level::Warn: return "warn";
    case Level::Error: return "error";
    case Level::Fatal: return "fatal";
    case Level::Off: return "off";
    }
    return "?";
}

void set_level(Level level) noexcept {
    state().level.store(level, std::memory_order_relaxed);
}

Level level() noexcept {
    return state().level.load(std::memory_order_relaxed);
}

bool enabled(Level level) noexcept {
    return level != Level::Off && level >= log::level();
}

SinkId add_sink(Sink sink) {
    auto& s = state();
    const std::scoped_lock lock(s.mutex);
    const SinkId id = s.next_id++;
    s.sinks.emplace_back(id, std::move(sink));
    return id;
}

void remove_sink(SinkId id) {
    auto& s = state();
    const std::scoped_lock lock(s.mutex);
    std::erase_if(s.sinks, [id](const auto& entry) { return entry.first == id; });
}

void remove_all_sinks() {
    auto& s = state();
    const std::scoped_lock lock(s.mutex);
    s.sinks.clear();
}

SinkId add_console_sink(bool use_color) {
    const bool color = use_color && stderr_is_terminal();
    if (color) {
        enable_terminal_colors();
    }
    return add_sink([color](const Record& record) {
        std::string line;
        if (color) {
            line = std::format("\x1b[90m[{:>10.3f}]\x1b[0m {}[{:<5}]\x1b[0m {}", record.uptime_s,
                               color_for(record.level), to_string(record.level), record.message);
        } else {
            line = std::format("[{:>10.3f}] [{:<5}] {}", record.uptime_s, to_string(record.level),
                               record.message);
        }
        if (record.level >= Level::Warn) {
            line += std::format("  ({}:{})", file_name_only(record.where.file_name()),
                                record.where.line());
        }
        line += '\n';
        write_stderr(line);
        if (record.level >= Level::Error) {
            std::fflush(stderr);
        }
    });
}

Result<SinkId> add_file_sink(const std::filesystem::path& path) {
    auto file = std::make_shared<std::ofstream>(path, std::ios::out | std::ios::trunc);
    if (!file->is_open()) {
        return fail(ErrorCode::IoError, "could not open log file '{}'", path.string());
    }
    return add_sink([file](const Record& record) {
        *file << std::format("{:%FT%T}Z [{:>10.3f}] [{:<5}] {} ({}:{})\n",
                             std::chrono::floor<std::chrono::milliseconds>(record.wall_time),
                             record.uptime_s, to_string(record.level), record.message,
                             file_name_only(record.where.file_name()), record.where.line());
        if (record.level >= Level::Warn) {
            file->flush();
        }
    });
}

void write(Level level, std::string_view message, std::source_location where) {
    if (!enabled(level)) {
        return;
    }
    auto& s = state();
    const Record record{
        .level = level,
        .message = message,
        .where = where,
        .wall_time = std::chrono::system_clock::now(),
        .uptime_s = std::chrono::duration<f64>(std::chrono::steady_clock::now() - s.start).count(),
    };

    const std::scoped_lock lock(s.mutex);
    if (s.sinks.empty()) {
        // Nothing set up yet: never drop errors silently.
        if (level >= Level::Error) {
            write_stderr(std::format("[{}] {} ({}:{})\n", to_string(level), message,
                                     file_name_only(where.file_name()), where.line()));
        }
        return;
    }
    for (const auto& [id, sink] : s.sinks) {
        sink(record);
    }
}

} // namespace plato::log
