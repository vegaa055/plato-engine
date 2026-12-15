#include <plato/core/result.hpp>

#include <doctest/doctest.h>

#include <format>
#include <string>

namespace {

plato::Result<int> parse_positive(int value) {
    if (value <= 0) {
        return plato::fail(plato::ErrorCode::InvalidArgument, "expected positive, got {}", value);
    }
    return value;
}

} // namespace

TEST_CASE("Result carries a value or an error") {
    const auto ok = parse_positive(5);
    REQUIRE(ok.has_value());
    CHECK(*ok == 5);

    const auto bad = parse_positive(-2);
    REQUIRE_FALSE(bad.has_value());
    CHECK(bad.error().code == plato::ErrorCode::InvalidArgument);
    CHECK(bad.error().message == "expected positive, got -2");
}

TEST_CASE("Error formats as code and message") {
    const plato::Error error{plato::ErrorCode::NotFound, "no asset 'body.pluto'"};
    CHECK(std::format("{}", error) == "not found: no asset 'body.pluto'");
}

TEST_CASE("Result<> for operations without a value") {
    const plato::Result<> ok{};
    CHECK(ok.has_value());
}
