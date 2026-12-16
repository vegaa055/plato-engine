// The world, the hierarchy's links, and how they survive every way of removing an
// entity.
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world.hpp>

#include <doctest/doctest.h>

#include <vector>

using namespace plato;
using namespace plato::ecs;

namespace {

std::vector<Entity> list_children(const World& world, Entity entity) {
    std::vector<Entity> result;
    for (const Entity child : children(world.registry(), entity)) {
        result.push_back(child);
    }
    return result;
}

/// Every link agrees with every other: parents count and list exactly the children
/// that name them, and the sibling links run both ways.
void check_links(const World& world) {
    const Registry& registry = world.registry();
    for (auto [entity, node] : registry.view<Hierarchy>().each()) {
        u32 count = 0;
        Entity previous = null_entity;
        for (const Entity child : children(registry, entity)) {
            REQUIRE(registry.valid(child));
            const Hierarchy& link = registry.get<Hierarchy>(child);
            CHECK(link.parent == entity);
            CHECK(link.previous_sibling == previous);
            previous = child;
            ++count;
        }
        CHECK(count == node.children);
        if (node.parent != null_entity) {
            REQUIRE(registry.valid(node.parent));
            bool listed = false;
            for (const Entity sibling : children(registry, node.parent)) {
                listed = listed || sibling == entity;
            }
            CHECK(listed);
        }
    }
}

} // namespace

TEST_CASE("a world creates and destroys entities") {
    World world;
    CHECK(world.size() == 0);
    const Entity a = world.create();
    const Entity b = world.create();
    CHECK(world.size() == 2);
    CHECK(world.alive(a));
    world.destroy(a);
    CHECK_FALSE(world.alive(a));
    CHECK(world.alive(b));
    CHECK(world.size() == 1);
    world.destroy(a); // already gone: nothing happens
    world.destroy(null_entity);
    CHECK(world.size() == 1);

    world.resources().emplace<int>(42);
    world.clear();
    CHECK(world.size() == 0);
    CHECK(world.resources().get<int>() == 42); // resources stay
}

TEST_CASE("children are kept in the order they were attached") {
    World world;
    const Entity parent = world.create();
    const Entity a = world.create();
    const Entity b = world.create();
    const Entity c = world.create();
    for (const Entity child : {a, b, c}) {
        REQUIRE(set_parent(world, child, parent));
    }
    CHECK(list_children(world, parent) == std::vector{a, b, c});
    CHECK(child_count(world.registry(), parent) == 3);
    CHECK(parent_of(world.registry(), b) == parent);
    CHECK(parent_of(world.registry(), parent) == null_entity);
    check_links(world);

    SUBCASE("detaching the middle, first or last child keeps the rest linked") {
        detach(world, b);
        CHECK(list_children(world, parent) == std::vector{a, c});
        detach(world, a);
        CHECK(list_children(world, parent) == std::vector{c});
        REQUIRE(set_parent(world, a, parent));
        detach(world, a);
        CHECK(list_children(world, parent) == std::vector{c});
        CHECK(parent_of(world.registry(), a) == null_entity);
        check_links(world);
    }
    SUBCASE("re-parenting moves the child to the end of its new parent's list") {
        const Entity other = world.create();
        REQUIRE(set_parent(world, a, other));
        CHECK(list_children(world, parent) == std::vector{b, c});
        CHECK(list_children(world, other) == std::vector{a});
        REQUIRE(set_parent(world, a, parent));
        CHECK(list_children(world, parent) == std::vector{b, c, a});
        REQUIRE(set_parent(world, a, parent)); // same parent: no change
        CHECK(list_children(world, parent) == std::vector{b, c, a});
        check_links(world);
    }
}

TEST_CASE("set_parent refuses cycles and dead entities, changing nothing") {
    World world;
    const Entity root = world.create();
    const Entity middle = world.create();
    const Entity leaf = world.create();
    REQUIRE(set_parent(world, middle, root));
    REQUIRE(set_parent(world, leaf, middle));
    CHECK(is_descendant_of(world.registry(), leaf, root));
    CHECK_FALSE(is_descendant_of(world.registry(), root, leaf));

    CHECK_FALSE(set_parent(world, root, root));
    CHECK_FALSE(set_parent(world, root, leaf)); // root under its own grandchild
    CHECK_FALSE(set_parent(world, middle, leaf));
    const Entity dead = world.create();
    world.destroy(dead);
    CHECK_FALSE(set_parent(world, dead, root));
    CHECK_FALSE(set_parent(world, leaf, dead));
    CHECK(parent_of(world.registry(), leaf) == middle);
    CHECK(parent_of(world.registry(), root) == null_entity);
    check_links(world);
}

TEST_CASE("destroying an entity through the world takes its descendants with it") {
    World world;
    const Entity keep = world.create();
    const Entity root = world.create();
    const Entity a = world.create();
    const Entity b = world.create();
    const Entity a1 = world.create();
    REQUIRE(set_parent(world, root, keep));
    REQUIRE(set_parent(world, a, root));
    REQUIRE(set_parent(world, b, root));
    REQUIRE(set_parent(world, a1, a));

    world.destroy(root);
    for (const Entity gone : {root, a, b, a1}) {
        CHECK_FALSE(world.alive(gone));
    }
    CHECK(world.alive(keep));
    CHECK(child_count(world.registry(), keep) == 0);
    CHECK(list_children(world, keep).empty());
    check_links(world);
}

TEST_CASE("removing an entity any other way detaches its children") {
    World world;
    const Entity grandparent = world.create();
    const Entity parent = world.create();
    const Entity sibling = world.create();
    const Entity child_a = world.create();
    const Entity child_b = world.create();
    REQUIRE(set_parent(world, parent, grandparent));
    REQUIRE(set_parent(world, sibling, grandparent));
    REQUIRE(set_parent(world, child_a, parent));
    REQUIRE(set_parent(world, child_b, parent));

    SUBCASE("destroyed through the registry") {
        world.registry().destroy(parent);
    }
    SUBCASE("its Hierarchy removed") {
        world.registry().remove<Hierarchy>(parent);
        CHECK(world.alive(parent));
    }
    CHECK(world.alive(child_a));
    CHECK(world.alive(child_b));
    CHECK(parent_of(world.registry(), child_a) == null_entity);
    CHECK(parent_of(world.registry(), child_b) == null_entity);
    CHECK(list_children(world, grandparent) == std::vector{sibling});
    check_links(world);
}

TEST_CASE("clearing a world with hierarchies is safe") {
    World world;
    Entity previous = world.create();
    for (int i = 0; i < 50; ++i) {
        const Entity next = world.create();
        world.registry().emplace<Transform>(next);
        REQUIRE(set_parent(world, next, previous));
        previous = next;
    }
    world.clear();
    CHECK(world.size() == 0);
    CHECK(world.registry().view<Hierarchy>().empty());
}

TEST_CASE("a parent can have thousands of children") {
    World world;
    const Entity parent = world.create();
    std::vector<Entity> attached;
    for (int i = 0; i < 3000; ++i) {
        const Entity child = world.create();
        REQUIRE(set_parent(world, child, parent));
        attached.push_back(child);
    }
    CHECK(list_children(world, parent) == attached);
    // Remove every third one, then check every link.
    for (usize i = 0; i < attached.size(); i += 3) {
        world.destroy(attached[i]);
    }
    CHECK(child_count(world.registry(), parent) == 2000);
    check_links(world);
}
