#include <plato/core/assert.hpp>

#include <doctest/doctest.h>

#include <string>
#include <vector>

namespace {

struct Failure {
    std::string expression;
    std::string message;
};

std::vector<Failure>& failures() {
    static std::vector<Failure> list;
    return list;
}

plato::AssertAction record_failure(const plato::AssertInfo& info) {
    failures().push_back({std::string(info.expression), std::string(info.message)});
    return plato::AssertAction::Continue;
}

// Routes assertion failures into failures() for the duration of a test.
class AssertCapture {
public:
    AssertCapture()
        : previous_(plato::set_assert_handler(&record_failure)) {
        failures().clear();
    }
    ~AssertCapture() { plato::set_assert_handler(previous_); }

    AssertCapture(const AssertCapture&) = delete;
    AssertCapture& operator=(const AssertCapture&) = delete;
    AssertCapture(AssertCapture&&) = delete;
    AssertCapture& operator=(AssertCapture&&) = delete;

private:
    plato::AssertHandler previous_;
};

} // namespace

TEST_CASE("PLATO_VERIFY reports failures with expression and message") {
    AssertCapture capture;
    const int bodies = 0;

    PLATO_VERIFY(bodies > 0, "scenario has {} bodies", bodies);
    PLATO_VERIFY(bodies == 0);

    REQUIRE(failures().size() == 1);
    CHECK(failures()[0].expression == "bodies > 0");
    CHECK(failures()[0].message == "scenario has 0 bodies");
}

TEST_CASE("PLATO_VERIFY without a message") {
    AssertCapture capture;
    PLATO_VERIFY(1 + 1 == 3);
    REQUIRE(failures().size() == 1);
    CHECK(failures()[0].message.empty());
}

TEST_CASE("PLATO_ASSERT is active only when asserts are enabled") {
    AssertCapture capture;
    int evaluations = 0;
    PLATO_ASSERT(++evaluations < 0, "count {}", evaluations);

#if defined(PLATO_ENABLE_ASSERTS) && PLATO_ENABLE_ASSERTS
    CHECK(evaluations == 1);
    CHECK(failures().size() == 1);
#else
    CHECK(evaluations == 0); // condition must not even be evaluated
    CHECK(failures().empty());
#endif
}
