#include <plato/core/log.hpp>

#include <doctest/doctest.h>

#include <string>
#include <string_view>
#include <vector>

namespace {

struct Captured {
    plato::log::Level level;
    std::string message;
    std::string file;
};

// Installs a capturing sink for the duration of a test, restoring the level after.
class LogCapture {
public:
    LogCapture()
        : previous_level_(plato::log::level())
        , sink_(plato::log::add_sink([this](const plato::log::Record& record) {
            records.push_back(
                {record.level, std::string(record.message), std::string(record.where.file_name())});
        })) {}

    ~LogCapture() {
        plato::log::remove_sink(sink_);
        plato::log::set_level(previous_level_);
    }

    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    LogCapture(LogCapture&&) = delete;
    LogCapture& operator=(LogCapture&&) = delete;

    std::vector<Captured> records;

private:
    plato::log::Level previous_level_;
    plato::log::SinkId sink_;
};

} // namespace

TEST_CASE("log messages are formatted and reach sinks") {
    LogCapture capture;
    plato::log::set_level(plato::log::Level::Debug);

    PLATO_LOG_INFO("{} bodies, dt = {:.1f} s", 3, 60.0);

    REQUIRE(capture.records.size() == 1);
    CHECK(capture.records[0].level == plato::log::Level::Info);
    CHECK(capture.records[0].message == "3 bodies, dt = 60.0 s");
    CHECK(std::string_view(capture.records[0].file).ends_with("test_log.cpp"));
}

TEST_CASE("messages below the level are dropped") {
    LogCapture capture;
    plato::log::set_level(plato::log::Level::Warn);

    PLATO_LOG_DEBUG("hidden");
    PLATO_LOG_INFO("hidden");
    PLATO_LOG_WARN("shown");
    PLATO_LOG_ERROR("shown");

    CHECK(capture.records.size() == 2);
    CHECK_FALSE(plato::log::enabled(plato::log::Level::Info));
    CHECK(plato::log::enabled(plato::log::Level::Error));
}

TEST_CASE("Off disables everything") {
    LogCapture capture;
    plato::log::set_level(plato::log::Level::Off);
    PLATO_LOG_FATAL("hidden");
    CHECK(capture.records.empty());
}

TEST_CASE("trace logging is compiled out by default") {
    LogCapture capture;
    plato::log::set_level(plato::log::Level::Trace);
    const int unused_otherwise = 7;
    PLATO_LOG_TRACE("value {}", unused_otherwise);
#if defined(PLATO_ENABLE_TRACE_LOG)
    CHECK(capture.records.size() == 1);
#else
    CHECK(capture.records.empty());
#endif
}

TEST_CASE("removed sinks stop receiving messages") {
    std::vector<std::string> seen;
    const auto id = plato::log::add_sink(
        [&seen](const plato::log::Record& record) { seen.emplace_back(record.message); });
    const auto previous = plato::log::level();
    plato::log::set_level(plato::log::Level::Info);

    PLATO_LOG_INFO("one");
    plato::log::remove_sink(id);
    PLATO_LOG_INFO("two");

    plato::log::set_level(previous);
    REQUIRE(seen.size() == 1);
    CHECK(seen[0] == "one");
}
