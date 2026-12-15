// Error handling: functions that can fail return Result<T> = std::expected<T, Error>.
// Exceptions are not used for expected failures (missing files, bad data).
#pragma once

#include <plato/core/types.hpp>

#include <expected>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace plato {

enum class ErrorCode : u16 {
    Unknown,
    InvalidArgument,
    NotFound,
    AlreadyExists,
    AccessDenied,
    IoError,
    InvalidData,
    Unsupported,
    OutOfMemory,
    GraphicsApi, ///< A graphics API (Vulkan) call failed.
};

[[nodiscard]] constexpr std::string_view to_string(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::Unknown: return "unknown";
    case ErrorCode::InvalidArgument: return "invalid argument";
    case ErrorCode::NotFound: return "not found";
    case ErrorCode::AlreadyExists: return "already exists";
    case ErrorCode::AccessDenied: return "access denied";
    case ErrorCode::IoError: return "I/O error";
    case ErrorCode::InvalidData: return "invalid data";
    case ErrorCode::Unsupported: return "unsupported";
    case ErrorCode::OutOfMemory: return "out of memory";
    case ErrorCode::GraphicsApi: return "graphics API error";
    }
    return "unknown";
}

struct Error {
    ErrorCode code = ErrorCode::Unknown;
    std::string message;
};

template <class T = void>
using Result = std::expected<T, Error>;

/// Build a failed Result: `return fail(ErrorCode::NotFound, "no asset '{}'", name);`
template <class... Args>
[[nodiscard]] std::unexpected<Error> fail(ErrorCode code, std::format_string<Args...> fmt,
                                          Args&&... args) {
    return std::unexpected(Error{code, std::format(fmt, std::forward<Args>(args)...)});
}

} // namespace plato

template <>
struct std::formatter<plato::Error> {
    constexpr auto parse(std::format_parse_context& ctx) { return ctx.begin(); }
    auto format(const plato::Error& error, std::format_context& ctx) const {
        return std::format_to(ctx.out(), "{}: {}", plato::to_string(error.code), error.message);
    }
};
