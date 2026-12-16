#include "scene.hpp"

#include <plato/core/log.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/reflect/registry.hpp>

#include <utility>

namespace sandbox {

namespace {

// --- Input ---------------------------------------------------------------------------

void ship_controls(ecs::World& world, const ecs::SystemContext&) {
    const ActionMap& actions = world.resources().get<ActionMap>();
    auto& commands = world.resources().get<ShipCommands>().pending;
    // Edges become commands; held input is sampled, so every tick this frame reads the
    // same value.
    if (actions.pressed(boost_action)) {
        commands.push_back(ShipCommand::Boost);
    }
    if (actions.pressed(reset_action)) {
        commands.push_back(ShipCommand::Reset);
    }
    dvec3 thrust(static_cast<f64>(actions.value(thrust_x_action)),
                 static_cast<f64>(actions.value(thrust_y_action)), 0.0);
    if (world.resources().get<InputFocus>().camera_flying) {
        thrust = dvec3(0.0);
    }
    if (glm::length(thrust) > 1.0) {
        thrust = glm::normalize(thrust);
    }
    for (auto [entity, controls] : world.registry().view<ShipControls>().each()) {
        controls.thrust = thrust;
    }
}

void scripted_thrust(ecs::World& world, const ecs::SystemContext&) {
    for (auto [entity, controls] : world.registry().view<ShipControls>().each()) {
        controls.thrust = dvec3(1.0, 0.0, 0.0);
    }
}

// --- Sim -----------------------------------------------------------------------------

/// Copies a ship's definition into its Ship component when the definition changes. The
/// ship keeps its position and velocity: a new start position is used at the next reset.
void ship_tuning(ecs::World& world, const ecs::SystemContext&) {
    for (auto [entity, tuning, ship] : world.registry().view<ShipTuning, Ship>().each()) {
        if (!tuning.def.ready() || tuning.def.version() == tuning.applied) {
            continue;
        }
        const ShipDef& def = *tuning.def;
        ship.mass = def.mass;
        ship.max_thrust = def.max_thrust;
        ship.boost_delta_v = def.boost_delta_v;
        ship.start.position = def.start_position;
        if (tuning.applied != 0) {
            PLATO_LOG_INFO("Ship tuning: {} version {}: {} kg, {} N ({} m/s^2), boost {} m/s",
                           tuning.def.name(), tuning.def.version(), def.mass, def.max_thrust,
                           def.max_thrust / def.mass, def.boost_delta_v);
        }
        tuning.applied = tuning.def.version();
    }
}

void ship_commands(ecs::World& world, const ecs::SystemContext&) {
    auto& pending = world.resources().get<ShipCommands>().pending;
    for (const ShipCommand command : pending) {
        for (auto [entity, ship, controls, velocity] :
             world.registry().view<Ship, ShipControls, Velocity>().each()) {
            switch (command) {
            case ShipCommand::Boost: {
                const dvec3 direction = glm::length(controls.thrust) > 0.0
                                            ? glm::normalize(controls.thrust)
                                            : dvec3(0.0, 1.0, 0.0);
                velocity.linear += direction * ship.boost_delta_v;
                break;
            }
            case ShipCommand::Reset:
                velocity.linear = dvec3(0.0);
                ecs::teleport(world, entity, ship.start); // no streak across the screen
                break;
            }
        }
    }
    pending.clear();
}

void ship_thrust(ecs::World& world, const ecs::SystemContext& context) {
    for (auto [entity, ship, controls, velocity] :
         world.registry().view<Ship, ShipControls, Velocity>().each()) {
        const dvec3 acceleration = controls.thrust * (ship.max_thrust / ship.mass);
        velocity.linear += acceleration * context.dt;
    }
}

/// Semi-implicit (symplectic) Euler: velocities were updated first, by Ship thrust.
void integrate_velocity(ecs::World& world, const ecs::SystemContext& context) {
    for (auto [entity, transform, velocity] :
         world.registry().view<ecs::Transform, Velocity>().each()) {
        transform.position += velocity.linear * context.dt;
    }
}

/// dq/dt = 1/2 w q. Exact for a constant w over one tick: rotate by |w| dt about w.
void spin(ecs::World& world, const ecs::SystemContext& context) {
    for (auto [entity, transform, spinning] :
         world.registry().view<ecs::Transform, Spin>().each()) {
        const f64 rate = glm::length(spinning.angular_velocity);
        if (rate > 0.0) {
            const dquat step = glm::angleAxis(rate * context.dt, spinning.angular_velocity / rate);
            transform.rotation = glm::normalize(step * transform.rotation);
        }
    }
}

// --- Extract and Render --------------------------------------------------------------

void collect_meshes(ecs::World& world, const ecs::SystemContext& context) {
    auto& instances = world.resources().get<RenderList>().instances;
    instances.clear();
    const ecs::Registry& registry = world.registry();
    for (auto [entity, mesh, latest] : registry.view<RenderMesh, ecs::WorldTransform>().each()) {
        const ecs::Transform shown =
            ecs::interpolated_world_transform(registry, entity, context.alpha);
        instances.push_back({.mesh = mesh.mesh,
                             .position = shown.position,
                             .orientation = shown.rotation,
                             .scale = shown.scale,
                             .tint = mesh.tint});
    }
}

void draw(ecs::World& world, const ecs::SystemContext& context) {
    DrawRequest& request = world.resources().get<DrawRequest>();
    request.error.reset();
    if (request.renderer == nullptr) {
        return;
    }
    const auto drawn =
        request.renderer->draw({.camera = request.camera,
                                .meshes = world.resources().get<RenderList>().instances,
                                .time = context.time,
                                .background_color = request.background_color,
                                .nebula_tint = request.nebula_tint,
                                .overlay = request.overlay});
    if (!drawn) {
        request.error = drawn.error();
    }
}

// --- Building ------------------------------------------------------------------------

ecs::Entity spawn(ecs::World& world, const ecs::Transform& transform,
                  ecs::Entity parent = ecs::null_entity) {
    const ecs::Entity entity = world.create();
    world.registry().emplace<ecs::Transform>(entity, transform);
    if (parent != ecs::null_entity) {
        static_cast<void>(ecs::set_parent(world, entity, parent));
    }
    return entity;
}

void add_mesh(ecs::World& world, ecs::Entity entity, const std::optional<SceneMeshes>& meshes,
              render::MeshHandle SceneMeshes::*which, vec3 tint = vec3(1.0F)) {
    if (meshes) {
        world.registry().emplace<RenderMesh>(entity,
                                             RenderMesh{.mesh = (*meshes).*which, .tint = tint});
    }
}

/// Boxes scattered around the origin, for a sense of depth and motion. Deterministic.
void spawn_box_field(ecs::World& world, const std::optional<SceneMeshes>& meshes) {
    u64 seed = 0x9E3779B97F4A7C15ULL;
    const auto random = [&seed] { // splitmix64, mapped to [0, 1)
        seed += 0x9E3779B97F4A7C15ULL;
        u64 z = seed;
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        return static_cast<f64>((z ^ (z >> 31U)) >> 11U) * 0x1.0p-53;
    };
    for (int i = 0; i < 400; ++i) {
        const dvec3 position(random() * 2.0 - 1.0, random() * 2.0 - 1.0, random() * 2.0 - 1.0);
        if (glm::length(position) > 1.0 || glm::length(position) < 0.1) {
            continue; // a ball, with room left around the spinning cube
        }
        const dvec3 axis = glm::normalize(dvec3(random() - 0.5, random() - 0.5, random() - 0.5));
        const f64 size = 0.4 + 2.0 * random() * random();
        const auto shade = static_cast<f32>(0.35 + 0.5 * random());
        const ecs::Entity box = spawn(world, {.position = position * 120.0,
                                              .rotation = glm::angleAxis(random() * 6.28, axis),
                                              .scale = dvec3(size, size * (0.5 + random()), size)});
        add_mesh(world, box, meshes, &SceneMeshes::box, vec3(shade, shade * 0.95F, shade * 0.9F));
    }
    // Something big and far away: 2 km across, 20 km out.
    const ecs::Entity far_box =
        spawn(world, {.position = dvec3(-8000.0, 3000.0, -18000.0),
                      .rotation = glm::angleAxis(0.6, glm::normalize(dvec3(1.0, 2.0, 0.5))),
                      .scale = dvec3(2000.0)});
    add_mesh(world, far_box, meshes, &SceneMeshes::box, vec3(0.55F, 0.5F, 0.6F));
}

} // namespace

std::optional<SceneMeshes> create_scene_meshes(render::Renderer& renderer) {
    const vec3 face_colors[6] = {{0.9F, 0.2F, 0.15F},  {0.25F, 0.9F, 0.9F}, // +x red, -x cyan
                                 {0.25F, 0.85F, 0.2F}, {0.9F, 0.3F, 0.85F}, // +y green, -y magenta
                                 {0.2F, 0.35F, 0.95F}, {0.95F, 0.85F, 0.2F}}; // +z blue, -z yellow
    auto cube = renderer.create_mesh(render::make_box(vec3(1.0F), face_colors), "Cube");
    auto box = renderer.create_mesh(render::make_box(vec3(0.5F), vec3(1.0F)), "Box");
    auto ship = renderer.create_mesh(
        render::make_box(vec3(0.35F, 0.8F, 0.2F), vec3(0.85F, 0.8F, 0.7F)), "Ship");
    for (const auto* created : {&cube, &box, &ship}) {
        if (!*created) {
            PLATO_LOG_FATAL("Could not create the scene's meshes: {}", created->error());
            return std::nullopt;
        }
    }
    return SceneMeshes{.cube = *cube, .box = *box, .ship = *ship};
}

Result<> register_types(reflect::TypeRegistry& types) {
    for (auto added : {types.add<ShipDef>("sandbox.ShipDef"), types.add<Ship>("sandbox.Ship"),
                       types.add<Velocity>("sandbox.Velocity"), types.add<Spin>("sandbox.Spin")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return {};
}

Result<> ShipDef::validate() const {
    if (!(mass > 0.0)) {
        return fail(ErrorCode::InvalidData, "mass must be positive, not {}", mass);
    }
    if (!(max_thrust >= 0.0) || !(boost_delta_v >= 0.0)) {
        return fail(ErrorCode::InvalidData, "max_thrust and boost_delta_v must not be negative");
    }
    return {};
}

Scene build_scene(ecs::World& world, ActionMap actions, const std::optional<SceneMeshes>& meshes,
                  const assets::AssetHandle<ShipDef>& ship_def) {
    PLATO_ASSERT(ship_def.ready(), "build_scene needs the ship's definition loaded");
    const ShipDef& ship = *ship_def;
    world.resources().emplace<ActionMap>(std::move(actions));
    world.resources().emplace<ShipCommands>();
    world.resources().emplace<InputFocus>();
    world.resources().emplace<RenderList>();
    world.resources().emplace<DrawRequest>();

    Scene scene;
    const ecs::Transform ship_start{.position = ship.start_position};
    scene.ship = spawn(world, ship_start);
    world.registry().emplace<Ship>(scene.ship, Ship{.mass = ship.mass,
                                                    .max_thrust = ship.max_thrust,
                                                    .boost_delta_v = ship.boost_delta_v,
                                                    .start = ship_start});
    world.registry().emplace<ShipTuning>(
        scene.ship, ShipTuning{.def = ship_def, .applied = ship_def.version()});
    world.registry().emplace<ShipControls>(scene.ship);
    world.registry().emplace<Velocity>(scene.ship);
    add_mesh(world, scene.ship, meshes, &SceneMeshes::ship);
    for (const f64 side : {-1.0, 1.0}) {
        const ecs::Entity pod = spawn(
            world, {.position = dvec3(side * 0.47, -0.5, 0.0), .scale = dvec3(0.12, 0.45, 0.12)},
            scene.ship);
        add_mesh(world, pod, meshes, &SceneMeshes::box, vec3(0.95F, 0.55F, 0.2F));
    }

    scene.cube = spawn(world, {});
    world.registry().emplace<Spin>(scene.cube, Spin{.angular_velocity = dvec3(0.3, 0.8, 0.15)});
    add_mesh(world, scene.cube, meshes, &SceneMeshes::cube);
    const dvec3 moon_offsets[] = {{2.6, 0.0, 0.0}, {0.0, 2.6, 0.0}, {0.0, 0.0, -2.6}};
    for (usize i = 0; i < std::size(moon_offsets); ++i) {
        const ecs::Entity moon =
            spawn(world, {.position = moon_offsets[i], .scale = dvec3(0.5)}, scene.cube);
        add_mesh(world, moon, meshes, &SceneMeshes::box, vec3(0.8F, 0.85F, 0.95F));
        if (i == 0) {
            // It spins about its own y, swinging its satellite around it.
            world.registry().emplace<Spin>(moon, Spin{.angular_velocity = dvec3(0.0, 2.5, 0.0)});
            const ecs::Entity satellite =
                spawn(world, {.position = dvec3(1.8, 0.0, 0.0), .scale = dvec3(0.35)}, moon);
            add_mesh(world, satellite, meshes, &SceneMeshes::box, vec3(1.0F, 0.85F, 0.3F));
        }
    }

    if (meshes) {
        spawn_box_field(world, meshes);
    }
    // Children were attached after their transforms: place everything now, so the first
    // frame needs no tick.
    ecs::update_world_transforms(world);
    ecs::store_previous_transforms(world);
    return scene;
}

void add_scene_systems(ecs::Schedule& schedule, bool scripted, bool rendering) {
    ecs::add_transform_systems(schedule);
    if (scripted) {
        schedule.add(ecs::Phase::Input, "Scripted thrust", scripted_thrust);
    } else {
        schedule.add(ecs::Phase::Input, "Ship controls", ship_controls);
    }
    schedule.add(ecs::Phase::Sim, "Ship tuning", ship_tuning);
    schedule.add(ecs::Phase::Sim, "Ship commands", ship_commands);
    schedule.add(ecs::Phase::Sim, "Ship thrust", ship_thrust);
    schedule.add(ecs::Phase::Sim, "Integrate velocity", integrate_velocity);
    schedule.add(ecs::Phase::Sim, "Spin", spin);
    if (rendering) {
        schedule.add(ecs::Phase::Extract, "Collect meshes", collect_meshes);
        schedule.add(ecs::Phase::Render, "Draw", draw);
    }
}

} // namespace sandbox
