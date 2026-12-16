#include "scene.hpp"

#include <plato/core/log.hpp>
#include <plato/ecs/commands.hpp>
#include <plato/ecs/events.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/types.hpp>
#include <plato/reflect/registry.hpp>

#include <utility>

namespace sandbox {

namespace {

// --- Input ---------------------------------------------------------------------------

void ship_controls(ecs::World& world, const ecs::SystemContext&) {
    const ActionMap& actions = world.resources().get<ActionMap>();
    // Edges become commands, read once by the next tick; held input is sampled, so
    // every tick this frame reads the same value.
    if (actions.pressed(boost_action)) {
        ecs::send_event(world, ShipCommand::Boost);
    }
    if (actions.pressed(reset_action)) {
        ecs::send_event(world, ShipCommand::Reset);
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

/// Copies a ship's definition into its Ship when the definition is new: first loaded
/// (the ship gets Ship and ShipControls, its start where it stands now) or reloaded
/// (the ship keeps its start, position and velocity).
void ship_tuning(ecs::World& world, const ecs::SystemContext& context) {
    ecs::Registry& registry = world.registry();
    for (auto [entity, tuning] : registry.view<ShipTuning>().each()) {
        const bool reloaded = tuning.def.seen != 0;
        if (!tuning.def.take_update()) {
            continue;
        }
        const ShipDef& def = *tuning.def;
        if (Ship* ship = registry.try_get<Ship>(entity)) {
            ship->mass = def.mass;
            ship->max_thrust = def.max_thrust;
            ship->boost_delta_v = def.boost_delta_v;
        } else {
            // Adding components to entities being iterated waits for the stage's end.
            const auto* placed = registry.try_get<ecs::Transform>(entity);
            context.commands().emplace(entity, Ship{.mass = def.mass,
                                                    .max_thrust = def.max_thrust,
                                                    .boost_delta_v = def.boost_delta_v,
                                                    .start = placed ? *placed : ecs::Transform{}});
            context.commands().emplace(entity, ShipControls{});
        }
        if (reloaded) {
            PLATO_LOG_INFO("Ship tuning: {} version {}: {} kg, {} N ({} m/s^2), boost {} m/s",
                           tuning.def.name, tuning.def.handle.version(), def.mass, def.max_thrust,
                           def.max_thrust / def.mass, def.boost_delta_v);
        }
    }
}

/// Queues a puff of exhaust: the prefab sandbox.puff, placed and moving as given.
void leave_puff(const ecs::SystemContext& context, const dvec3& position, const dvec3& velocity) {
    context.commands().push([position, velocity](ecs::World& w) {
        const SceneServices& services = w.resources().get<SceneServices>();
        if (!services.puff.ready()) {
            return;
        }
        auto puff = ecs::spawn_prefab(w, *services.puff, services.spawn_context());
        if (!puff) {
            PLATO_LOG_ERROR("Could not spawn a puff: {}", puff.error());
            return;
        }
        ecs::Registry& registry = w.registry();
        ecs::Transform placed = registry.get_or_emplace<ecs::Transform>(*puff);
        placed.position = position;
        ecs::teleport(w, *puff, placed);
        registry.emplace_or_replace<Velocity>(*puff, Velocity{.linear = velocity});
    });
}

void ship_commands(ecs::World& world, const ecs::SystemContext& context) {
    for (const ShipCommand command : ecs::read_events<ShipCommand>(world, context)) {
        for (auto [entity, ship, controls, velocity] :
             world.registry().view<Ship, ShipControls, Velocity>().each()) {
            switch (command) {
            case ShipCommand::Boost: {
                const dvec3 direction = glm::length(controls.thrust) > 0.0
                                            ? glm::normalize(controls.thrust)
                                            : dvec3(0.0, 1.0, 0.0);
                ecs::send_event(
                    world,
                    Boosted{.position =
                                world.registry().get<ecs::WorldTransform>(entity).value.position,
                            .velocity = velocity.linear,
                            .direction = direction});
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
}

/// A puff of exhaust behind each boost. It keeps the ship's old velocity, less a little
/// kick backwards.
void exhaust(ecs::World& world, const ecs::SystemContext& context) {
    for (const Boosted& boost : ecs::read_events<Boosted>(world, context)) {
        leave_puff(context, boost.position - boost.direction * 0.9,
                   boost.velocity - boost.direction * 2.0);
    }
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

void expire(ecs::World& world, const ecs::SystemContext& context) {
    for (auto [entity, lifetime] : world.registry().view<Lifetime>().each()) {
        lifetime.seconds -= context.dt;
        if (lifetime.seconds <= 0.0) {
            context.commands().destroy(entity);
        }
    }
}

// --- Extract and Render --------------------------------------------------------------

void collect_meshes(ecs::World& world, const ecs::SystemContext& context) {
    auto& instances = world.resources().get<RenderList>().instances;
    instances.clear();
    const auto& meshes = world.resources().get<MeshLibrary>().meshes;
    const ecs::Registry& registry = world.registry();
    for (auto [entity, model, latest] : registry.view<Model, ecs::WorldTransform>().each()) {
        const auto mesh = meshes.find(model.mesh);
        if (mesh == meshes.end()) {
            continue; // an unknown mesh name draws nothing (load_scene warns about it)
        }
        const ecs::Transform shown =
            ecs::interpolated_world_transform(registry, entity, context.alpha);
        instances.push_back({.mesh = mesh->second,
                             .position = shown.position,
                             .orientation = shown.rotation,
                             .scale = shown.scale,
                             .tint = model.tint});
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

Result<> ship_def_v1_to_v2(reflect::Json& document) {
    reflect::remove_field(document, "start_position");
    return {};
}

} // namespace

std::optional<MeshLibrary> create_meshes(render::Renderer& renderer) {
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
    MeshLibrary library;
    library.meshes.emplace("cube", *cube);
    library.meshes.emplace("box", *box);
    library.meshes.emplace("ship", *ship);
    return library;
}

Result<> register_types(reflect::TypeRegistry& types) {
    for (auto added :
         {types.add<ShipDef>("sandbox.ShipDef", 2), types.add<Velocity>("sandbox.Velocity"),
          types.add<Spin>("sandbox.Spin"), types.add<Model>("sandbox.Model"),
          types.add<ShipTuning>("sandbox.ShipTuning"), types.add<Lifetime>("sandbox.Lifetime")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    return types.add_migration<ShipDef>(1, ship_def_v1_to_v2);
}

Result<> add_components(ecs::ComponentTypes& components) {
    for (auto added :
         {components.add<ecs::Transform>(), components.add<Velocity>(), components.add<Spin>(),
          components.add<Model>(), components.add<ShipTuning>(), components.add<Lifetime>()}) {
        if (!added) {
            return added;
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

void init_world(ecs::World& world, ActionMap actions, SceneServices services, MeshLibrary meshes) {
    world.resources().emplace<ActionMap>(std::move(actions));
    world.resources().emplace<SceneServices>(std::move(services));
    world.resources().emplace<MeshLibrary>(std::move(meshes));
    ecs::add_events<ShipCommand>(world, ecs::EventCadence::Tick);
    ecs::add_events<Boosted>(world, ecs::EventCadence::Tick);
    world.resources().emplace<InputFocus>();
    world.resources().emplace<RenderList>();
    world.resources().emplace<DrawRequest>();
}

Result<ecs::Entity> load_scene(ecs::World& world, const ecs::WorldDef& scene) {
    SceneServices& services = world.resources().get<SceneServices>();
    const ecs::SpawnContext context = services.spawn_context();

    // A trial run first, so a scene that fails leaves the running one alone. Spawning is
    // cheap next to reading the file, and this keeps the real one in file order: into an
    // emptied world, entities come back in creation order, which saving relies on.
    std::vector<assets::AssetHandle<ShipDef>> defs; // kept loaded for the real run
    {
        ecs::World trial;
        auto spawned = ecs::spawn_world(trial, scene, context);
        if (!spawned) {
            return std::unexpected(std::move(spawned.error()));
        }
        const auto ships = trial.registry().view<ShipTuning>();
        if (ships.size() != 1) {
            return fail(ErrorCode::InvalidData, "the scene needs exactly one ship, not {}",
                        ships.size());
        }
        for (auto [entity, tuning] : ships.each()) {
            if (auto resolved = tuning.def.resolve_now(*services.assets); !resolved) {
                return fail(resolved.error().code, "the ship's tuning: {}",
                            resolved.error().message);
            }
            defs.push_back(tuning.def.handle);
        }
    }

    world.commands().clear();
    ecs::clear_events(world); // commands and boosts were for the old ship
    world.clear();
    auto spawned = ecs::spawn_world(world, scene, context);
    if (!spawned) {
        return std::unexpected(std::move(spawned.error())); // a prefab changed in between
    }
    ecs::Entity ship = ecs::null_entity;
    for (auto [entity, tuning] : world.registry().view<ShipTuning>().each()) {
        ship = entity;
        if (auto resolved = tuning.def.resolve_now(*services.assets); !resolved) {
            return std::unexpected(std::move(resolved.error()));
        }
    }
    // Tune the ship now, so the first frame's input already has its controls to set.
    ecs::Commands tuned;
    ship_tuning(world, {.command_queue = &tuned});
    tuned.apply(world);

    const auto& meshes = world.resources().get<MeshLibrary>().meshes;
    if (!meshes.empty()) {
        for (auto [entity, model] : world.registry().view<Model>().each()) {
            if (!meshes.contains(model.mesh)) {
                PLATO_LOG_WARN("Scene: no mesh named '{}' (there are cube, box and ship)",
                               model.mesh);
            }
        }
    }
    return ship;
}

void add_scene_systems(ecs::Schedule& schedule, bool scripted, bool rendering) {
    using ecs::Access;
    using ecs::Phase;
    ecs::add_transform_systems(schedule);
    if (scripted) {
        schedule.add(Phase::Input, "Scripted thrust", scripted_thrust,
                     Access().write<ShipControls>());
    } else {
        schedule.add(Phase::Input, "Ship controls", ship_controls,
                     Access()
                         .read_resource<ActionMap, InputFocus>()
                         .send_events<ShipCommand>()
                         .write<ShipControls>());
    }
    // Ship tuning reads its asset through the handle: the asset registry is thread-safe.
    schedule.add(Phase::Sim, "Ship tuning", ship_tuning,
                 Access().write<ShipTuning, Ship>().read<ecs::Transform>());
    schedule.add(Phase::Sim, "Ship commands", ship_commands,
                 Access()
                     .read_events<ShipCommand>()
                     .send_events<Boosted>()
                     .read<Ship, ShipControls, ecs::Hierarchy>()
                     .write<Velocity, ecs::Transform, ecs::WorldTransform,
                            ecs::PreviousWorldTransform>()); // teleport settles the ship
    schedule.add(Phase::Sim, "Exhaust", exhaust, Access().read_events<Boosted>());
    schedule.add(Phase::Sim, "Ship thrust", ship_thrust,
                 Access().read<Ship, ShipControls>().write<Velocity>());
    schedule.add(Phase::Sim, "Integrate velocity", integrate_velocity,
                 Access().read<Velocity>().write<ecs::Transform>());
    schedule.add(Phase::Sim, "Spin", spin, Access().read<Spin>().write<ecs::Transform>());
    schedule.add(Phase::Sim, "Expire", expire, Access().write<Lifetime>());
    if (rendering) {
        // The renderer is not thread-safe: these two run alone (no Access).
        schedule.add(Phase::Extract, "Collect meshes", collect_meshes);
        schedule.add(Phase::Render, "Draw", draw);
    }
}

} // namespace sandbox
