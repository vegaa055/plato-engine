// The inspector and the value editor: the parts that are logic (rotations as angles,
// which types are editable, undoing invalid edits, adding components) and a smoke test
// that draws both tabs, with ImGui and no window or GPU, changing nothing by itself.
#include <plato/assets/asset_registry.hpp>
#include <plato/core/file.hpp>
#include <plato/core/jobs.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/types.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/ui/inspector.hpp>
#include <plato/ui/value_editor.hpp>

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <vector>

#include <imgui.h>

using namespace plato;
using namespace plato::ui;
namespace fs = std::filesystem;

struct Health {
    f64 points = 10.0;
    std::string label = "hull";

    [[nodiscard]] Result<> validate() const {
        if (points < 0.0) {
            return fail(ErrorCode::InvalidData, "points must not be negative, not {}", points);
        }
        return {};
    }
};

/// A field reflect does not know: editable only as JSON.
struct Inventory {
    std::vector<i32> items;
};

struct Ballast {
    ecs::Transform offset;
    vec3 tint{1.0F};
};

struct EngineDef {
    f64 thrust = 100.0;
    dquat facing{1.0, 0.0, 0.0, 0.0};

    [[nodiscard]] Result<> validate() const {
        if (thrust < 0.0) {
            return fail(ErrorCode::InvalidData, "thrust must not be negative");
        }
        return {};
    }
};

namespace {

struct Fixture {
    reflect::TypeRegistry types;
    ecs::ComponentTypes components{types};

    Fixture() {
        REQUIRE(ecs::register_types(types));
        REQUIRE(types.add<Health>("test.Health"));
        REQUIRE(types.add<Inventory>("test.Inventory"));
        REQUIRE(types.add<Ballast>("test.Ballast"));
        REQUIRE(types.add<EngineDef>("test.EngineDef"));
        REQUIRE(components.add<ecs::Transform>());
        REQUIRE(components.add<Health>());
        REQUIRE(components.add<Inventory>());
    }

    [[nodiscard]] const ecs::ComponentType& type(std::string_view name) const {
        const ecs::ComponentType* found = components.find(name);
        REQUIRE(found != nullptr);
        return *found;
    }
};

/// A folder of its own under the system temp folder, removed afterwards.
class TempDir {
public:
    TempDir() {
        static std::atomic<int> counter = 0;
        path_ = fs::temp_directory_path() /
                std::format("plato-ui-test-{}-{}",
                            std::chrono::steady_clock::now().time_since_epoch().count(), counter++);
        fs::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    [[nodiscard]] const fs::path& path() const noexcept { return path_; }

private:
    fs::path path_;
};

class ImGuiContextScope {
public:
    ImGuiContextScope() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1280.0F, 720.0F);
        io.DeltaTime = 1.0F / 60.0F;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    }
    ~ImGuiContextScope() { ImGui::DestroyContext(); }
    ImGuiContextScope(const ImGuiContextScope&) = delete;
    ImGuiContextScope& operator=(const ImGuiContextScope&) = delete;
};

} // namespace

TEST_CASE("Rotations are edited as yaw, pitch and roll in degrees") {
    const dvec3 angles(30.0, 20.0, -10.0);
    const dquat rotation = from_euler_degrees(angles);
    const dvec3 back = to_euler_degrees(rotation);
    CHECK(back.x == doctest::Approx(30.0));
    CHECK(back.y == doctest::Approx(20.0));
    CHECK(back.z == doctest::Approx(-10.0));
    // Yaw alone turns about +y.
    const dvec3 turned = from_euler_degrees({90.0, 0.0, 0.0}) * dvec3(0.0, 0.0, -1.0);
    CHECK(turned.x == doctest::Approx(-1.0));
    CHECK(turned.y == doctest::Approx(0.0).epsilon(1e-12));
    // Any rotation comes back the same (up to sign).
    const dquat any = glm::normalize(dquat(0.3, -0.5, 0.7, 0.2));
    CHECK(std::abs(glm::dot(from_euler_degrees(to_euler_degrees(any)), any)) ==
          doctest::Approx(1.0));
}

TEST_CASE("Types whose fields all have widgets are fully editable") {
    const Fixture fixture;
    CHECK(fully_editable(fixture.types, *fixture.types.find<Health>()));
    CHECK(fully_editable(fixture.types, *fixture.types.find<ecs::Transform>()));
    CHECK(fully_editable(fixture.types, *fixture.types.find<Ballast>())); // nested struct
    CHECK_FALSE(fully_editable(fixture.types, *fixture.types.find<Inventory>()));
}

TEST_CASE("An edit that fails validation is undone") {
    const Fixture fixture;
    ecs::World world;
    const ecs::Entity entity = world.create();
    world.registry().emplace<Health>(entity, Health{.points = 10.0, .label = "hull"});
    const ecs::ComponentType& health = fixture.type("test.Health");

    auto before = health.write(*health.info, world.registry(), entity);
    REQUIRE(before);
    static_cast<Health*>(health.get(world.registry(), entity))->points = -5.0;
    const auto refused = finish_component_edit(world, health, entity, *before);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().message.contains("must not be negative"));
    CHECK(world.registry().get<Health>(entity).points == 10.0);

    before = health.write(*health.info, world.registry(), entity);
    REQUIRE(before);
    static_cast<Health*>(health.get(world.registry(), entity))->points = 3.0;
    CHECK(finish_component_edit(world, health, entity, *before));
    CHECK(world.registry().get<Health>(entity).points == 3.0);
}

TEST_CASE("Editing a transform settles the entity and its children") {
    const Fixture fixture;
    ecs::World world;
    ecs::Registry& registry = world.registry();
    const ecs::Entity parent = world.create();
    const ecs::Entity child = world.create();
    registry.emplace<ecs::Transform>(parent);
    registry.emplace<ecs::Transform>(child, ecs::Transform{.position = {1.0, 0.0, 0.0}});
    REQUIRE(ecs::set_parent(world, child, parent));
    ecs::update_world_transforms(world);
    const ecs::ComponentType& transform = fixture.type("plato.Transform");

    const auto before = transform.write(*transform.info, registry, parent);
    REQUIRE(before);
    static_cast<ecs::Transform*>(transform.get(registry, parent))->position = {0.0, 5.0, 0.0};
    REQUIRE(finish_component_edit(world, transform, parent, *before));
    const dvec3 expected(1.0, 5.0, 0.0);
    CHECK(registry.get<ecs::WorldTransform>(child).value.position == expected);
    CHECK(registry.get<ecs::PreviousWorldTransform>(child).value.position == expected);
}

TEST_CASE("Components can be added with their defaults; entities are labelled by name") {
    const Fixture fixture;
    ecs::World world;
    const ecs::Entity entity = world.create();
    CHECK(entity_label(world.registry(), entity) == std::format("#{}", entt::to_entity(entity)));
    world.registry().emplace<ecs::Name>(entity, ecs::Name{.value = "probe"});
    CHECK(entity_label(world.registry(), entity) == "probe");

    REQUIRE(add_default_component(world, fixture.type("test.Health"), entity));
    CHECK(world.registry().get<Health>(entity).points == 10.0);
    CHECK(world.registry().get<Health>(entity).label == "hull");
    REQUIRE(add_default_component(world, fixture.type("plato.Transform"), entity));
    CHECK(world.registry().all_of<ecs::WorldTransform>(entity));
}

TEST_CASE("The inspector draws both tabs and changes nothing by itself") {
    const Fixture fixture;
    const TempDir dir;
    REQUIRE(files::write_text(dir.path() / "engine.def.json",
                              R"({ "$type": "test.EngineDef@1", "$id": "test.engine",
                                   "thrust": 250 })"));
    JobSystem jobs({.worker_threads = 1});
    auto assets =
        assets::AssetRegistry::create({.types = &fixture.types, .jobs = &jobs, .root = dir.path()});
    REQUIRE(assets);
    auto engine = assets->load_now<EngineDef>("test.engine");
    REQUIRE(engine);

    ecs::World world;
    ecs::Registry& registry = world.registry();
    const ecs::Entity ship = world.create();
    registry.emplace<ecs::Name>(ship, ecs::Name{.value = "ship"});
    registry.emplace<ecs::Transform>(ship);
    registry.emplace<Health>(ship);
    registry.emplace<Inventory>(ship, Inventory{.items = {1, 2, 3}});
    const ecs::Entity pod = world.create();
    registry.emplace<ecs::Transform>(pod);
    REQUIRE(ecs::set_parent(world, pod, ship));

    const ImGuiContextScope imgui;
    Inspector inspector;
    const InspectorContext context{
        .world = &world, .components = &fixture.components, .assets = &*assets};
    const auto frame = [&] {
        ImGui::NewFrame();
        inspector.draw(context);
        ImGui::Render();
        CHECK(ImGui::GetDrawData()->Valid);
    };
    frame(); // nothing selected
    inspector.select(ship);
    frame();
    frame();
    CHECK(inspector.selected() == ship);
    inspector.select(pod);
    frame();

    inspector.show_tab(InspectorTab::Definitions);
    frame();
    inspector.select_asset(engine->id());
    frame();
    frame();

    world.destroy(pod); // a selected entity that goes away is deselected
    inspector.show_tab(InspectorTab::Entities);
    frame();
    CHECK(inspector.selected() == ecs::null_entity);

    CHECK(registry.get<Health>(ship).points == 10.0);
    CHECK(registry.get<Inventory>(ship).items.size() == 3);
    CHECK(assets->update().empty()); // no edit was applied
    CHECK(engine->version() == 1);
    CHECK((*engine)->thrust == 250.0);
}
