#include <plato/core/id.hpp>

#include <doctest/doctest.h>

#include <format>
#include <set>
#include <unordered_set>

using plato::AssetId;
using plato::Uuid;
using namespace plato::literals;

// Published FNV-1a 64-bit test vectors.
static_assert(plato::hash_fnv1a_64("") == 0xcbf29ce484222325ULL);
static_assert(plato::hash_fnv1a_64("a") == 0xaf63dc4c8601ec8cULL);
static_assert(plato::hash_fnv1a_64("foobar") == 0x85944171f73967e8ULL);

// Asset IDs are computed at compile time.
static_assert("body.earth"_id == AssetId("body.earth"));
static_assert("body.earth"_id != "body.moon"_id);
static_assert(!AssetId{}.is_valid());

TEST_CASE("AssetId") {
    const AssetId earth("body.earth");
    CHECK(earth.is_valid());
    CHECK(AssetId::from_value(earth.value()) == earth);
    CHECK(std::format("{}", AssetId::from_value(0xabcULL)) == "0x0000000000000abc");

    std::unordered_set<AssetId> ids{"a"_id, "b"_id, "a"_id};
    CHECK(ids.size() == 2);
}

TEST_CASE("Uuid::generate produces version 4 UUIDs") {
    const Uuid uuid = Uuid::generate();
    CHECK_FALSE(uuid.is_nil());
    CHECK((uuid.bytes()[6] >> 4U) == 4);       // version
    CHECK((uuid.bytes()[8] & 0xC0U) == 0x80U); // variant

    std::set<Uuid> seen;
    for (int i = 0; i < 1000; ++i) {
        seen.insert(Uuid::generate());
    }
    CHECK(seen.size() == 1000);
}

TEST_CASE("Uuid text round trip") {
    const Uuid original = Uuid::generate();
    const std::string text = original.to_string();
    REQUIRE(text.size() == 36);
    CHECK(text[8] == '-');
    CHECK(text[23] == '-');

    const auto parsed = Uuid::parse(text);
    REQUIRE(parsed.has_value());
    CHECK(*parsed == original);
    CHECK(std::format("{}", original) == text);
}

TEST_CASE("Uuid::parse") {
    SUBCASE("accepts upper case") {
        const auto parsed = Uuid::parse("0F8FAD5B-D9CB-469F-A165-70867728950E");
        REQUIRE(parsed.has_value());
        CHECK(parsed->to_string() == "0f8fad5b-d9cb-469f-a165-70867728950e");
    }
    SUBCASE("nil") {
        const auto parsed = Uuid::parse("00000000-0000-0000-0000-000000000000");
        REQUIRE(parsed.has_value());
        CHECK(parsed->is_nil());
    }
    SUBCASE("rejects bad input") {
        CHECK_FALSE(Uuid::parse("").has_value());
        CHECK_FALSE(Uuid::parse("0f8fad5b-d9cb-469f-a165-70867728950").has_value());  // short
        CHECK_FALSE(Uuid::parse("0f8fad5bxd9cb-469f-a165-70867728950e").has_value()); // dash
        CHECK_FALSE(Uuid::parse("0f8fad5b-d9cb-469f-a165-70867728950g").has_value()); // hex
        CHECK(Uuid::parse("nope").error().code == plato::ErrorCode::InvalidArgument);
    }
}
