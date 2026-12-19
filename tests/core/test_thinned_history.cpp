// ThinnedHistory: a whole run in bounded memory, evenly spread.
#include <plato/core/containers/thinned_history.hpp>

#include <doctest/doctest.h>

#include <vector>

using namespace plato;

TEST_CASE("a thinned history keeps everything until it is full, then every other value") {
    ThinnedHistory<int> history(4);
    CHECK(history.empty());
    const auto kept = [&history] {
        return std::vector<int>(history.values().begin(), history.values().end());
    };
    for (int i = 0; i < 4; ++i) {
        history.add(i);
    }
    CHECK(kept() == std::vector{0, 1, 2, 3});
    CHECK(history.stride() == 1);
    history.add(4); // full: 1 and 3 go
    CHECK(kept() == std::vector{0, 2, 4});
    CHECK(history.stride() == 2);
    for (int i = 5; i <= 8; ++i) {
        history.add(i);
    }
    CHECK(kept() == std::vector{0, 4, 8});
    CHECK(history.stride() == 4);
    CHECK(history.added() == 9);

    history.clear();
    CHECK(history.empty());
    history.add(7);
    history.add(8);
    CHECK(kept() == std::vector{7, 8});
}

TEST_CASE("however long the run, a thinned history spans it evenly and stays in bounds") {
    for (const usize capacity : {0U, 1U, 5U, 64U}) {
        CAPTURE(capacity);
        ThinnedHistory<u64> history(capacity);
        CHECK(history.capacity() >= 2);
        CHECK(history.capacity() % 2 == 0);
        bool right = true;
        for (u64 i = 0; i < 10'000; ++i) {
            history.add(i);
            const auto values = history.values();
            right = right && values.size() <= history.capacity() && values.front() == 0 &&
                    i - values.back() < history.stride();
            for (usize k = 0; k < values.size(); ++k) {
                right = right && values[k] == k * history.stride();
            }
        }
        CHECK(right);
        CHECK(history.size() >= history.capacity() / 2);
    }
}
