#include <plato/core/assert.hpp>
#include <plato/core/log.hpp>

#include <atomic>
#include <cstdlib>

namespace plato {
namespace {

std::atomic<AssertHandler> g_handler{nullptr};

} // namespace

AssertHandler set_assert_handler(AssertHandler handler) noexcept {
    return g_handler.exchange(handler);
}

AssertAction default_assert_handler(const AssertInfo& info) {
    if (info.message.empty()) {
        log::write(log::Level::Fatal, std::format("Assertion failed: {}", info.expression),
                   info.where);
    } else {
        log::write(log::Level::Fatal,
                   std::format("Assertion failed: {}: {}", info.expression, info.message),
                   info.where);
    }
    return is_debugger_attached() ? AssertAction::Break : AssertAction::Abort;
}

namespace detail {

AssertAction assert_failed(std::string_view expression, std::source_location where,
                           std::string_view message) {
    AssertHandler handler = g_handler.load();
    if (handler == nullptr) {
        handler = &default_assert_handler;
    }
    const AssertAction action = handler(AssertInfo{expression, message, where});
    if (action == AssertAction::Abort) {
        std::abort();
    }
    return action;
}

void unreachable(std::source_location where) {
    if (assert_failed("unreachable code reached", where) == AssertAction::Break) {
        PLATO_DEBUG_BREAK();
    }
    std::abort(); // Never continue past unreachable code, whatever the handler said.
}

} // namespace detail
} // namespace plato
