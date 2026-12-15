// Assertions.
//
//   PLATO_ASSERT(cond)                  checked in Debug (or with PLATO_ENABLE_ASSERTS=ON)
//   PLATO_ASSERT(cond, "fmt {}", x)     same, with a formatted message
//   PLATO_VERIFY(cond, ...)             always checked, in every build
//   PLATO_UNREACHABLE()                 reports and aborts, in every build
//
// A failed check calls the assert handler. The default handler logs a fatal message,
// then breaks into the debugger if one is attached, otherwise aborts. Tests install
// their own handler to observe failures.
#pragma once

#include <plato/core/platform.hpp>
#include <plato/core/types.hpp>

#include <format>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

namespace plato {

struct AssertInfo {
    std::string_view expression;
    std::string_view message;
    std::source_location where;
};

enum class AssertAction : u8 {
    Abort,    ///< Terminate the process.
    Break,    ///< Break into the debugger, then continue.
    Continue, ///< Carry on (tests only: the program is in an invalid state).
};

using AssertHandler = AssertAction (*)(const AssertInfo&);

/// Install a handler and return the previous one. Pass nullptr to restore the default.
AssertHandler set_assert_handler(AssertHandler handler) noexcept;

AssertAction default_assert_handler(const AssertInfo& info);

namespace detail {

AssertAction assert_failed(std::string_view expression, std::source_location where,
                           std::string_view message = {});

[[noreturn]] void unreachable(std::source_location where);

template <class... Args>
[[nodiscard]] std::string format_assert(std::format_string<Args...> fmt, Args&&... args) {
    return std::format(fmt, std::forward<Args>(args)...);
}

} // namespace detail
} // namespace plato

#define PLATO_DETAIL_CHECK(cond, ...)                                                              \
    do {                                                                                           \
        if (!(cond)) [[unlikely]] {                                                                \
            if (::plato::detail::assert_failed(                                                    \
                    #cond, std::source_location::current()                                         \
                               __VA_OPT__(, ::plato::detail::format_assert(__VA_ARGS__))) ==       \
                ::plato::AssertAction::Break) {                                                    \
                PLATO_DEBUG_BREAK();                                                               \
            }                                                                                      \
        }                                                                                          \
    } while (false)

#define PLATO_VERIFY(cond, ...) PLATO_DETAIL_CHECK(cond __VA_OPT__(, ) __VA_ARGS__)

#if defined(PLATO_ENABLE_ASSERTS) && PLATO_ENABLE_ASSERTS
#define PLATO_ASSERT(cond, ...) PLATO_DETAIL_CHECK(cond __VA_OPT__(, ) __VA_ARGS__)
#else
// Disabled: never evaluated, but still type-checked so variables stay "used".
#define PLATO_ASSERT(cond, ...)                                                                    \
    do {                                                                                           \
        if constexpr (false) {                                                                     \
            static_cast<void>(cond);                                                               \
            __VA_OPT__(static_cast<void>(::plato::detail::format_assert(__VA_ARGS__));)            \
        }                                                                                          \
    } while (false)
#endif

#define PLATO_UNREACHABLE() ::plato::detail::unreachable(std::source_location::current())
