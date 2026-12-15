#include <plato/core/containers/handle.hpp>
#include <plato/core/containers/slot_map.hpp>

#include <doctest/doctest.h>

#include <format>
#include <memory>
#include <random>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using plato::Handle;
using plato::SlotMap;
using plato::u32;

namespace {
struct Mesh {};
struct Texture {};
} // namespace

// Handles to different things cannot be mixed up.
static_assert(!std::is_convertible_v<Handle<Mesh>, Handle<Texture>>);
static_assert(sizeof(Handle<Mesh>) == 8);
static_assert(std::is_trivially_copyable_v<Handle<Mesh>>);
static_assert(Handle<Mesh>{}.is_null());

TEST_CASE("Handle basics") {
    const Handle<Mesh> handle(7, 3);
    CHECK(handle);
    CHECK(handle.index() == 7);
    CHECK(handle.generation() == 3);
    CHECK(Handle<Mesh>::from_u64(handle.to_u64()) == handle);
    CHECK(std::format("{}", handle) == "Handle(7:3)");
    CHECK(std::format("{}", Handle<Mesh>{}) == "Handle(null)");

    std::unordered_set<Handle<Mesh>> set{handle, Handle<Mesh>(7, 4), handle};
    CHECK(set.size() == 2);
}

TEST_CASE("SlotMap insert, lookup and erase") {
    SlotMap<std::string> names;
    const auto sun = names.insert("Sun");
    const auto earth = names.insert("Earth");
    const auto moon = names.insert("Moon");
    CHECK(names.size() == 3);
    CHECK(names[earth] == "Earth");

    CHECK(names.erase(sun));
    CHECK_FALSE(names.contains(sun));
    CHECK(names.get(sun) == nullptr);
    CHECK_FALSE(names.erase(sun)); // already gone

    // The last value moved into the hole, but handles are unaffected.
    CHECK(names.size() == 2);
    CHECK(*names.get(earth) == "Earth");
    CHECK(*names.get(moon) == "Moon");

    CHECK_FALSE(names.contains(Handle<std::string>{}));
    CHECK_FALSE(names.contains(Handle<std::string>(99, 1)));
}

TEST_CASE("a reused slot does not revive old handles") {
    SlotMap<int> map;
    const auto first = map.insert(1);
    map.erase(first);
    const auto second = map.insert(2);

    CHECK(second.index() == first.index()); // slot reused
    CHECK(second.generation() != first.generation());
    CHECK(map.get(first) == nullptr);
    CHECK(*map.get(second) == 2);
    CHECK(map.slot_count() == 1);
}

TEST_CASE("clear invalidates every handle") {
    SlotMap<int> map;
    const auto a = map.insert(1);
    const auto b = map.insert(2);
    map.clear();
    CHECK(map.empty());
    CHECK_FALSE(map.contains(a));
    CHECK_FALSE(map.contains(b));

    const auto c = map.insert(3);
    CHECK(map.contains(c));
    CHECK_FALSE(map.contains(a));
}

TEST_CASE("iteration is dense and handle_at maps back to values") {
    SlotMap<int> map;
    std::vector<Handle<int>> handles;
    for (int i = 0; i < 10; ++i) {
        handles.push_back(map.insert(i));
    }
    for (int i = 0; i < 10; i += 2) {
        map.erase(handles[static_cast<std::size_t>(i)]);
    }

    int sum = 0;
    for (const int value : map) {
        sum += value;
    }
    CHECK(sum == 1 + 3 + 5 + 7 + 9);

    for (std::size_t i = 0; i < map.size(); ++i) {
        CHECK(map.get(map.handle_at(i)) == &map.values()[i]);
    }
}

TEST_CASE("SlotMap holds move-only values") {
    SlotMap<std::unique_ptr<int>> map;
    const auto a = map.emplace(std::make_unique<int>(1));
    const auto b = map.emplace(std::make_unique<int>(2));
    map.erase(a);
    CHECK(**map.get(b) == 2);
}

TEST_CASE("SlotMap matches a reference map under random operations") {
    SlotMap<int> map;
    std::unordered_map<std::uint64_t, int> expected; // handle -> value
    std::vector<Handle<int>> live;
    std::vector<Handle<int>> dead;
    std::mt19937 random(12345); // fixed seed: reproducible

    for (int step = 0; step < 20'000; ++step) {
        const bool insert = live.empty() || random() % 3 != 0;
        if (insert) {
            const auto handle = map.insert(step);
            expected[handle.to_u64()] = step;
            live.push_back(handle);
        } else {
            const std::size_t pick = random() % live.size();
            const auto handle = live[pick];
            REQUIRE(map.erase(handle));
            expected.erase(handle.to_u64());
            live[pick] = live.back();
            live.pop_back();
            dead.push_back(handle);
        }
    }

    REQUIRE(map.size() == expected.size());
    for (const auto handle : live) {
        REQUIRE(map.get(handle) != nullptr);
        CHECK(*map.get(handle) == expected[handle.to_u64()]);
    }
    for (const auto handle : dead) {
        CHECK_FALSE(map.contains(handle));
    }
}
