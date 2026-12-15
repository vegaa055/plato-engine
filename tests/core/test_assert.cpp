#include <plato/core/assert.hpp>

#include <doctest/doctest.h>

#include "support/assert_capture.hpp"

using plato::test::AssertCapture;

TEST_CASE("PLATO_VERIFY reports failures with expression and message") {
    const AssertCapture capture;
    const int bodies = 0;

    PLATO_VERIFY(bodies > 0, "scenario has {} bodies", bodies);
    PLATO_VERIFY(bodies == 0);

    REQUIRE(capture.failures().size() == 1);
    CHECK(capture.failures()[0].expression == "bodies > 0");
    CHECK(capture.failures()[0].message == "scenario has 0 bodies");
}

TEST_CASE("PLATO_VERIFY without a message") {
    const AssertCapture capture;
    PLATO_VERIFY(1 + 1 == 3);
    REQUIRE(capture.failures().size() == 1);
    CHECK(capture.failures()[0].message.empty());
}

TEST_CASE("PLATO_ASSERT is active only when asserts are enabled") {
    const AssertCapture capture;
    int evaluations = 0;
    PLATO_ASSERT(++evaluations < 0, "count {}", evaluations);

    if constexpr (plato::test::asserts_enabled) {
        CHECK(evaluations == 1);
        CHECK(capture.failures().size() == 1);
    } else {
        CHECK(evaluations == 0); // condition must not even be evaluated
        CHECK(capture.failures().empty());
    }
}
