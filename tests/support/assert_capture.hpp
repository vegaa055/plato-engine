// Test helper: routes assertion failures into a list instead of aborting.
//
//   AssertCapture capture;
//   PLATO_VERIFY(false, "boom");
//   CHECK(capture.failures().size() == 1);
#pragma once

#include <plato/core/assert.hpp>

#include <string>
#include <vector>

namespace plato::test {

struct AssertFailure {
    std::string expression;
    std::string message;
};

class AssertCapture {
public:
    AssertCapture()
        : previous_(set_assert_handler(&record)) {
        storage().clear();
    }
    ~AssertCapture() { set_assert_handler(previous_); }

    AssertCapture(const AssertCapture&) = delete;
    AssertCapture& operator=(const AssertCapture&) = delete;
    AssertCapture(AssertCapture&&) = delete;
    AssertCapture& operator=(AssertCapture&&) = delete;

    [[nodiscard]] const std::vector<AssertFailure>& failures() const { return storage(); }

private:
    static std::vector<AssertFailure>& storage() {
        static std::vector<AssertFailure> list;
        return list;
    }

    static AssertAction record(const AssertInfo& info) {
        storage().push_back({std::string(info.expression), std::string(info.message)});
        return AssertAction::Continue;
    }

    AssertHandler previous_;
};

/// True when PLATO_ASSERT is compiled in for this build.
inline constexpr bool asserts_enabled =
#if defined(PLATO_ENABLE_ASSERTS) && PLATO_ENABLE_ASSERTS
    true;
#else
    false;
#endif

} // namespace plato::test
