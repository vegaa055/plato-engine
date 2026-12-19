// The type registry, JSON and binary files, and migrations between schema versions.
#include <plato/reflect/registry.hpp>

#include <doctest/doctest.h>

#include <bit>
#include <cmath>
#include <string>
#include <vector>

using namespace plato;
using namespace plato::reflect;

// Named, not anonymous: glaze cannot name the members of an unnamed namespace's types on MSVC.
namespace reflect_tests {

struct Engine {
    f64 thrust = 0.0;
    std::string name;

    friend bool operator==(const Engine&, const Engine&) = default;
};

/// Version 3 of a ship definition. Its history:
///   v1: {mass, thrust, start_height}
///   v2: "thrust" renamed "max_thrust"
///   v3: "start_height" became a position, "start"
struct Ship {
    f64 mass = 1000.0;
    f64 max_thrust = 2000.0;
    dvec3 start{0.0};
    dquat facing{1.0, 0.0, 0.0, 0.0};
    std::vector<Engine> engines;
    bool docked = false;
    i32 crew = 3;
    std::string callsign = "Plato-1";

    friend bool operator==(const Ship&, const Ship&) = default;
};

/// The same type as it was at version 1, to write old files with.
struct ShipV1 {
    f64 mass = 0.0;
    f64 thrust = 0.0;
    f64 start_height = 0.0;
};

Result<> ship_v1_to_v2(Json& document) {
    rename_field(document, "thrust", "max_thrust");
    return {};
}

Result<> ship_v2_to_v3(Json& document) {
    f64 height = 0.0;
    if (Json* old = find_field(document, "start_height")) {
        const auto* number = old->get_if<f64>();
        if (number == nullptr) {
            return fail(ErrorCode::InvalidData, "start_height is not a number");
        }
        height = *number;
        remove_field(document, "start_height");
    }
    set_field(document, "start", Json{0.0, height, 0.0});
    return {};
}

TypeRegistry ship_registry() {
    TypeRegistry types;
    REQUIRE(types.add<Engine>("test.Engine"));
    REQUIRE(types.add<Ship>("test.Ship", 3));
    REQUIRE(types.add_migration<Ship>(1, ship_v1_to_v2));
    REQUIRE(types.add_migration<Ship>(2, ship_v2_to_v3));
    return types;
}

Ship sample_ship() {
    Ship ship;
    ship.mass = 1250.5;
    ship.max_thrust = 4.2e3;
    ship.start = dvec3(1.0, -6.0, 1e9);
    ship.facing = glm::angleAxis(0.75, glm::normalize(dvec3(1.0, 2.0, 3.0)));
    ship.engines = {{.thrust = 1500.0, .name = "main"}, {.thrust = 25.0, .name = "rcs \"fore\""}};
    ship.docked = true;
    ship.crew = -2;
    ship.callsign = "Ganymede \xE2\x9C\x93"; // UTF-8
    return ship;
}

// Reflected types must be declared at namespace scope, not inside a function.
struct A {
    int x = 0;
};
struct B {
    int y = 0;
};
struct Numbers {
    std::vector<f64> values;
};
struct Unknown {
    int x = 0;
};

/// A type with its own checks.
struct Tank {
    f64 capacity = 1.0; ///< m^3
    f64 fill = 0.0;     ///< fraction

    [[nodiscard]] Result<> validate() const {
        if (!(capacity > 0.0)) {
            return fail(ErrorCode::InvalidData, "capacity must be positive");
        }
        if (!(fill >= 0.0 && fill <= 1.0)) {
            return fail(ErrorCode::InvalidData, "fill must be in [0, 1], not {}", fill);
        }
        return {};
    }
};

std::string text_of(std::span<const std::byte> bytes) {
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

} // namespace reflect_tests

using namespace reflect_tests;

TEST_CASE("the registry knows primitives, names, fields and their types") {
    TypeRegistry types = ship_registry();
    for (const char* primitive : {"bool", "i32", "u64", "f64", "string", "dvec3", "dquat"}) {
        REQUIRE(types.find(primitive) != nullptr);
        CHECK(types.find(primitive)->kind == TypeKind::Primitive);
    }
    const TypeInfo* ship = types.find<Ship>();
    REQUIRE(ship != nullptr);
    CHECK(types.find("test.Ship") == ship);
    CHECK(ship->name == "test.Ship");
    CHECK(ship->version == 3);
    CHECK(ship->type_tag() == "test.Ship@3");
    CHECK(ship->kind == TypeKind::Struct);
    CHECK(ship->size == sizeof(Ship));
    REQUIRE(ship->fields.size() == 8);
    CHECK(ship->fields[0].name == "mass");
    CHECK(ship->fields[0].type == type_key<f64>());
    CHECK(types.find_key(ship->fields[2].type)->name == "dvec3");
    CHECK(types.find_key(ship->fields[3].type)->name == "dquat");
    CHECK(ship->fields[4].type == type_key<std::vector<Engine>>()); // not registered
    CHECK(types.find_key(ship->fields[4].type) == nullptr);
    CHECK(types.find_key(ship->fields[6].type)->name == "i32");
    CHECK(types.types().back() == ship);

    // Fields by address, without knowing the type at compile time.
    Ship value;
    *static_cast<f64*>(ship->field(&value, 1)) = 99.0;
    static_cast<dvec3*>(ship->field(&value, 2))->y = 7.0;
    CHECK(value.max_thrust == 99.0);
    CHECK(value.start.y == 7.0);
    const Ship& constant = value;
    CHECK(*static_cast<const i32*>(ship->field(&constant, 6)) == 3);
}

TEST_CASE("registration refuses duplicates and bad names") {
    TypeRegistry types;
    REQUIRE(types.add<A>("test.A"));
    CHECK(types.add<B>("test.A").error().code == ErrorCode::AlreadyExists);
    CHECK(types.add<A>("test.A2").error().code == ErrorCode::AlreadyExists);
    for (const char* bad : {"", ".a", "a.", "a..b", "a b", "a@1", "a-b"}) {
        CHECK_FALSE(types.add<B>(bad));
    }
    CHECK_FALSE(types.add<B>("test.B", 0));
    CHECK(types.add<B>("test.B"));
    CHECK(types.find("test.B") != nullptr);
}

TEST_CASE("JSON files start with their type and round-trip exactly") {
    const TypeRegistry types = ship_registry();
    const Ship ship = sample_ship();
    const auto text = to_json(types, ship);
    REQUIRE(text);
    CHECK(text->starts_with("{\n  \"$type\": \"test.Ship@3\",\n  \"mass\": 1250.5,\n"));
    CHECK(text->find("\n  \"start\": [1, -6, 1000000000],\n") != std::string::npos);
    CHECK(text->find("\n  \"engines\": [{\n    \"thrust\": 1500,") != std::string::npos);
    CHECK(text->ends_with("}\n"));

    const auto back = from_json<Ship>(types, *text);
    REQUIRE(back);
    CHECK(*back == ship);
    CHECK(peek_json_type(*text).value() == TypeTag{.name = "test.Ship", .version = 3});
}

TEST_CASE("doubles survive a round trip bit for bit") {
    TypeRegistry types;
    REQUIRE(types.add<Numbers>("test.Numbers"));
    Numbers numbers{.values = {0.1 + 0.2, 1e-300, 6.02214076e23, std::numbers::pi, -0.0, 5e-324,
                               1.7976931348623157e308, 1.0 / 3.0}};
    const auto back = from_json<Numbers>(types, to_json(types, numbers).value());
    REQUIRE(back);
    REQUIRE(back->values.size() == numbers.values.size());
    for (usize i = 0; i < numbers.values.size(); ++i) {
        CHECK(std::bit_cast<u64>(back->values[i]) == std::bit_cast<u64>(numbers.values[i]));
    }
}

TEST_CASE("reading is strict about keys and types, and says where") {
    const TypeRegistry types = ship_registry();

    SUBCASE("members left out keep their defaults") {
        const auto ship = from_json<Ship>(types, R"({"$type": "test.Ship@3", "crew": 12})");
        REQUIRE(ship);
        CHECK(ship->crew == 12);
        CHECK(ship->mass == 1000.0);
        CHECK(ship->callsign == "Plato-1");
    }
    SUBCASE("an unknown key is an error with its position") {
        const auto ship = from_json<Ship>(types, R"({"$type": "test.Ship@3", "mas": 5})");
        REQUIRE_FALSE(ship);
        CHECK(ship.error().code == ErrorCode::InvalidData);
        CHECK(ship.error().message.find("unknown_key") != std::string::npos);
        CHECK(ship.error().message.find("test.Ship") != std::string::npos);
    }
    SUBCASE("errors give the line and column in the file as written") {
        const auto ship = from_json<Ship>(types, "{\n"
                                                 "  \"mass\": 5,\n"
                                                 "  \"crew\": 2,\n"
                                                 "  \"max_thrsut\": 9,\n"
                                                 "  \"$type\": \"test.Ship@3\"\n"
                                                 "}\n");
        REQUIRE_FALSE(ship);
        CHECK(ship.error().message.find("4:4: unknown_key") != std::string::npos);
        // The comma before the blanked "$type" (the last member) is blanked with it.
        CHECK(ship.error().message.find("\"max_thrsut\": 9 ") != std::string::npos);
    }
    SUBCASE("$type may come anywhere, and escaped strings around it do not confuse it") {
        const auto ship = from_json<Ship>(
            types, R"({"callsign": "a \"quoted\", {name}", "$type": "test.Ship@3", "crew": 4})");
        REQUIRE(ship);
        CHECK(ship->callsign == "a \"quoted\", {name}");
        CHECK(ship->crew == 4);
        const auto last = from_json<Ship>(types, R"({"crew": 5, "$type": "test.Ship@3"})");
        REQUIRE(last);
        CHECK(last->crew == 5);
        const auto only = from_json<Ship>(types, R"({"$type":"test.Ship@3"})");
        REQUIRE(only);
        CHECK(*only == Ship{});
        const auto nested = from_json<Ship>(
            types, R"({"engines": [{"name": "$type", "thrust": 1}], "$type": "test.Ship@3"})");
        REQUIRE(nested);
        CHECK(nested->engines.at(0).name == "$type");
    }
    SUBCASE("a value of the wrong type") {
        CHECK_FALSE(from_json<Ship>(types, R"({"$type": "test.Ship@3", "crew": "many"})"));
        CHECK_FALSE(from_json<Ship>(types, R"({"$type": "test.Ship@3", "start": [1, 2]})"));
    }
    SUBCASE("the file's type must be the one asked for") {
        const auto ship = from_json<Ship>(types, R"({"$type": "test.Engine@1"})");
        REQUIRE_FALSE(ship);
        CHECK(ship.error().message.find("holds a test.Engine") != std::string::npos);
    }
    SUBCASE("a file from a newer build is refused") {
        const auto ship = from_json<Ship>(types, R"({"$type": "test.Ship@4", "mass": 1})");
        REQUIRE_FALSE(ship);
        CHECK(ship.error().code == ErrorCode::Unsupported);
    }
    SUBCASE("documents without a usable $type") {
        CHECK_FALSE(from_json<Ship>(types, R"({"mass": 1})"));
        CHECK_FALSE(from_json<Ship>(types, R"({"$type": 3})"));
        CHECK_FALSE(from_json<Ship>(types, R"({"$type": "test.Ship"})"));
        CHECK_FALSE(from_json<Ship>(types, R"([1, 2])"));
        CHECK_FALSE(from_json<Ship>(types, R"({"$type": "test.Ship@3", )"));
    }
    SUBCASE("unregistered types") {
        const auto read = from_json<Unknown>(types, "{}");
        REQUIRE_FALSE(read);
        CHECK(read.error().code == ErrorCode::NotFound);
    }
}

TEST_CASE("type tags parse strictly") {
    CHECK(parse_type_tag("plato.Transform@12").value() ==
          TypeTag{.name = "plato.Transform", .version = 12});
    for (const char* bad : {"plato.Transform", "plato.Transform@", "plato.Transform@0",
                            "plato.Transform@x", "plato.Transform@1x", "@1", "a b@1"}) {
        CHECK_FALSE(parse_type_tag(bad));
    }
}

TEST_CASE("old files are migrated one version at a time") {
    const TypeRegistry types = ship_registry();

    const auto from_v1 = from_json<Ship>(
        types, R"({"$type": "test.Ship@1", "mass": 900, "thrust": 1500, "start_height": -6})");
    REQUIRE(from_v1);
    CHECK(from_v1->mass == 900.0);
    CHECK(from_v1->max_thrust == 1500.0);
    CHECK(from_v1->start == dvec3(0.0, -6.0, 0.0));

    const auto from_v2 = from_json<Ship>(
        types, R"({"$type": "test.Ship@2", "max_thrust": 10, "start_height": 4, "crew": 1})");
    REQUIRE(from_v2);
    CHECK(from_v2->max_thrust == 10.0);
    CHECK(from_v2->start == dvec3(0.0, 4.0, 0.0));
    CHECK(from_v2->crew == 1);

    SUBCASE("a failing migration reports the version it failed at") {
        const auto broken =
            from_json<Ship>(types, R"({"$type": "test.Ship@2", "start_height": "low"})");
        REQUIRE_FALSE(broken);
        CHECK(broken.error().message.find("from version 2") != std::string::npos);
        CHECK(broken.error().message.find("start_height is not a number") != std::string::npos);
    }
    SUBCASE("a gap in the migrations makes old files unreadable, not wrong") {
        TypeRegistry partial;
        REQUIRE(partial.add<Engine>("test.Engine"));
        REQUIRE(partial.add<Ship>("test.Ship", 3));
        REQUIRE(partial.add_migration<Ship>(2, ship_v2_to_v3));
        const auto old = from_json<Ship>(partial, R"({"$type": "test.Ship@1", "thrust": 1})");
        REQUIRE_FALSE(old);
        CHECK(old.error().code == ErrorCode::Unsupported);
        CHECK(from_json<Ship>(partial, R"({"$type": "test.Ship@2"})"));
    }
}

TEST_CASE("migrations must fit the type's versions") {
    TypeRegistry types = ship_registry();
    CHECK(types.add_migration<Ship>(1, ship_v1_to_v2).error().code == ErrorCode::AlreadyExists);
    CHECK_FALSE(types.add_migration<Ship>(0, ship_v1_to_v2));
    CHECK_FALSE(types.add_migration<Ship>(3, ship_v1_to_v2)); // 3 is current
    CHECK_FALSE(types.add_migration<Ship>(2, nullptr));
    CHECK_FALSE(types.add_migration<Engine>(1, ship_v1_to_v2)); // Engine is at version 1
    CHECK(types.add_migration<Unknown>(1, ship_v1_to_v2).error().code == ErrorCode::NotFound);
}

TEST_CASE("binary files round-trip, and are smaller") {
    const TypeRegistry types = ship_registry();
    const Ship ship = sample_ship();
    const auto bytes = to_binary(types, ship);
    REQUIRE(bytes);
    CHECK(text_of(*bytes).starts_with("PLTB"));
    CHECK(peek_binary_type(*bytes).value() == TypeTag{.name = "test.Ship", .version = 3});
    CHECK(bytes->size() < to_json(types, ship).value().size());

    const auto back = from_binary<Ship>(types, *bytes);
    REQUIRE(back);
    CHECK(*back == ship);

    SUBCASE("damaged files are errors, never crashes") {
        CHECK_FALSE(from_binary<Ship>(types, std::span(*bytes).first(3)));
        CHECK_FALSE(from_binary<Ship>(types, std::span(*bytes).first(14)));
        CHECK_FALSE(from_binary<Ship>(types, std::span(*bytes).first(bytes->size() - 5)));
        std::vector<std::byte> bad_magic = *bytes;
        bad_magic[0] = std::byte{'X'};
        CHECK_FALSE(from_binary<Ship>(types, bad_magic));
        std::vector<std::byte> newer = *bytes;
        newer[8 + std::string_view("test.Ship").size()] = std::byte{9}; // version 9
        CHECK(from_binary<Ship>(types, newer).error().code == ErrorCode::Unsupported);
        std::vector<std::byte> garbage = *bytes;
        for (usize i = 30; i < garbage.size(); i += 7) {
            garbage[i] = std::byte{0xFF};
        }
        static_cast<void>(from_binary<Ship>(types, garbage)); // must not crash
    }
}

TEST_CASE("old binary files are migrated through JSON") {
    TypeRegistry old_build;
    REQUIRE(old_build.add<ShipV1>("test.Ship", 1));
    const auto old_bytes =
        to_binary(old_build, ShipV1{.mass = 700.0, .thrust = 3000.0, .start_height = 12.5});
    REQUIRE(old_bytes);

    const TypeRegistry types = ship_registry();
    const auto ship = from_binary<Ship>(types, *old_bytes);
    REQUIRE(ship);
    CHECK(ship->mass == 700.0);
    CHECK(ship->max_thrust == 3000.0);
    CHECK(ship->start == dvec3(0.0, 12.5, 0.0));
}

TEST_CASE("type-erased reading and writing go through the same paths") {
    const TypeRegistry types = ship_registry();
    const TypeInfo& info = *types.find("test.Ship");
    const Ship ship = sample_ship();

    const auto text = info.write_json(info, &ship, {});
    REQUIRE(text);
    Ship from_text;
    REQUIRE(info.read_json(info, &from_text, *text));
    CHECK(from_text == ship);

    const auto bytes = info.write_binary(info, &ship);
    REQUIRE(bytes);
    Ship from_bytes;
    REQUIRE(info.read_binary(info, &from_bytes, *bytes));
    CHECK(from_bytes == ship);
}

TEST_CASE("document helpers") {
    Json document{{"a", 1.0}, {"b", "two"}};
    CHECK(find_field(document, "a") != nullptr);
    CHECK(find_field(document, "z") == nullptr);
    CHECK(rename_field(document, "a", "c"));
    CHECK_FALSE(rename_field(document, "a", "d"));
    CHECK(find_field(document, "c")->get<f64>() == 1.0);
    CHECK(remove_field(document, "b"));
    CHECK_FALSE(remove_field(document, "b"));
    set_field(document, "list", Json{1.0, 2.0});
    CHECK(find_field(document, "list")->is_array());
    Json number = 5.0;
    CHECK(find_field(number, "a") == nullptr);
    CHECK_FALSE(rename_field(number, "a", "b"));
}

TEST_CASE("\"$\" members are the file's header, not the type's") {
    const TypeRegistry types = ship_registry();
    SUBCASE("anywhere in the object") {
        for (const char* text :
             {R"({"$id": "ship.one", "$type": "test.Ship@3", "crew": 2})",
              R"({"crew": 2, "$id": "ship.one", "$type": "test.Ship@3"})",
              R"({"$type": "test.Ship@3", "crew": 2, "$note": {"a": [1, "$x"]}, "$id": "s"})",
              R"({"$a": 1, "$b": 2, "$type": "test.Ship@3", "$c": 3, "crew": 2, "$d": 4})"}) {
            CAPTURE(text);
            const auto ship = from_json<Ship>(types, text);
            REQUIRE(ship);
            CHECK(ship->crew == 2);
        }
    }
    SUBCASE("errors still point at the file's own lines") {
        const auto ship = from_json<Ship>(types, "{\n"
                                                 "  \"$type\": \"test.Ship@3\",\n"
                                                 "  \"$id\": \"ship.one\",\n"
                                                 "  \"crow\": 2\n"
                                                 "}\n");
        REQUIRE_FALSE(ship);
        CHECK(ship.error().message.find("4:4: unknown_key") != std::string::npos);
    }
    SUBCASE("migrations never see them") {
        const auto ship = from_json<Ship>(
            types,
            R"({"$type": "test.Ship@1", "$id": "ship.old", "thrust": 7, "start_height": 1})");
        REQUIRE(ship);
        CHECK(ship->max_thrust == 7.0);
    }
    SUBCASE("peek_json_header reads them without the type") {
        const auto header =
            peek_json_header(R"({"crew": 2, "$id": "ship.one", "$type": "test.Ship@2", "$n": 3})");
        REQUIRE(header);
        CHECK(header->type == TypeTag{.name = "test.Ship", .version = 2});
        CHECK(header->strings.size() == 1);
        CHECK(header->strings.at("$id") == "ship.one");
        CHECK_FALSE(peek_json_header(R"({"$id": "ship.one"})"));
    }
}

TEST_CASE("a type's validate() runs after every read") {
    TypeRegistry types;
    REQUIRE(types.add<Tank>("test.Tank"));
    const TypeInfo& info = *types.find<Tank>();
    REQUIRE(info.validate != nullptr);
    CHECK(ship_registry().find<Ship>()->validate == nullptr);

    CHECK(from_json<Tank>(types, R"({"$type": "test.Tank@1", "fill": 0.5})"));
    const auto empty = from_json<Tank>(types, R"({"$type": "test.Tank@1", "capacity": 0})");
    REQUIRE_FALSE(empty);
    CHECK(empty.error().code == ErrorCode::InvalidData);
    CHECK(empty.error().message == "test.Tank: capacity must be positive");

    // Binary files are checked too: one written from a value the checks refuse.
    const auto overfull = to_binary(types, Tank{.capacity = 2.0, .fill = 1.5});
    REQUIRE(overfull);
    const auto read = from_binary<Tank>(types, *overfull);
    REQUIRE_FALSE(read);
    CHECK(read.error().message.find("fill must be in [0, 1], not 1.5") != std::string::npos);

    const Tank good{.capacity = 3.0, .fill = 0.25};
    CHECK(info.validate(info, &good));
    const Tank bad{.capacity = -1.0, .fill = 0.0};
    CHECK_FALSE(info.validate(info, &bad));
}
