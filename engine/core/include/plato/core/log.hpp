// Logging.
//
//   PLATO_LOG_INFO("Loaded {} bodies in {:.2f} ms", count, ms);
//
// Messages go to every registered sink. With no sinks registered, only errors
// and fatals are printed (to stderr), so nothing important is lost before setup.
// Logs go to stderr, which keeps stdout free for data output (e.g. `simrun`).
//
// Sinks run while the logger's lock is held: a sink must not log.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <chrono>
#include <filesystem>
#include <format>
#include <functional>
#include <source_location>
#include <string_view>
#include <utility>

namespace plato::log {

enum class Level : u8 { Trace, Debug, Info, Warn, Error, Fatal, Off };

[[nodiscard]] std::string_view to_string(Level level) noexcept;

struct Record {
    Level level;
    std::string_view message;
    std::source_location where;
    std::chrono::system_clock::time_point wall_time;
    f64 uptime_s; ///< Seconds since the logger started.
};

using Sink = std::function<void(const Record&)>;
using SinkId = u32;

/// Messages below this level are dropped. Default: Debug in debug builds, Info otherwise.
void set_level(Level level) noexcept;
[[nodiscard]] Level level() noexcept;
[[nodiscard]] bool enabled(Level level) noexcept;

SinkId add_sink(Sink sink);
void remove_sink(SinkId id);
void remove_all_sinks();

/// Colored, human-readable output on stderr. Color is used only on a terminal.
SinkId add_console_sink(bool use_color = true);
/// Plain-text log file, truncated on open.
[[nodiscard]] Result<SinkId> add_file_sink(const std::filesystem::path& path);

void write(Level level, std::string_view message,
           std::source_location where = std::source_location::current());

template <class... Args>
void write_fmt(Level level, std::source_location where, std::format_string<Args...> fmt,
               Args&&... args) {
    if (!enabled(level)) {
        return;
    }
    write(level, std::format(fmt, std::forward<Args>(args)...), where);
}

} // namespace plato::log

#define PLATO_LOG(level, ...)                                                                      \
    ::plato::log::write_fmt(level, std::source_location::current(), __VA_ARGS__)

#define PLATO_LOG_DEBUG(...) PLATO_LOG(::plato::log::Level::Debug, __VA_ARGS__)
#define PLATO_LOG_INFO(...) PLATO_LOG(::plato::log::Level::Info, __VA_ARGS__)
#define PLATO_LOG_WARN(...) PLATO_LOG(::plato::log::Level::Warn, __VA_ARGS__)
#define PLATO_LOG_ERROR(...) PLATO_LOG(::plato::log::Level::Error, __VA_ARGS__)
#define PLATO_LOG_FATAL(...) PLATO_LOG(::plato::log::Level::Fatal, __VA_ARGS__)

// Trace logging is compiled out unless PLATO_ENABLE_TRACE_LOG is defined.
// The disabled form still type-checks its arguments.
#if defined(PLATO_ENABLE_TRACE_LOG)
#define PLATO_LOG_TRACE(...) PLATO_LOG(::plato::log::Level::Trace, __VA_ARGS__)
#else
#define PLATO_LOG_TRACE(...)                                                                       \
    do {                                                                                           \
        if constexpr (false) {                                                                     \
            PLATO_LOG(::plato::log::Level::Trace, __VA_ARGS__);                                    \
        }                                                                                          \
    } while (false)
#endif
