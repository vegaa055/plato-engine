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
    const RenderLibrary& library = world.resources().get<RenderLibrary>();
    const ecs::Registry& registry = world.registry();
    for (auto [entity, model, latest] : registry.view<Model, ecs::WorldTransform>().each()) {
        const render::MeshHandle mesh = library.find_mesh(model.mesh);
        if (mesh.is_null()) {
            continue; // an unknown mesh name draws nothing (load_scene warns about it)
        }
        const ecs::Transform shown =
            ecs::interpolated_world_transform(registry, entity, context.alpha);
        instances.push_back({.mesh = mesh,
                             .material = library.find_material(model.material),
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

/// Version 1 named the sandbox's built-in meshes ("box"); they are shape assets now.
Result<> model_v1_to_v2(reflect::Json& document) {
    if (reflect::Json* mesh = reflect::find_field(document, "mesh"); mesh != nullptr) {
        if (!mesh->is_string()) {
            return fail(ErrorCode::InvalidData, "mesh must be a string");
        }
        const std::string name = mesh->get<std::string>();
        if (name.find('.') == std::string::npos) {
            reflect::set_field(document, "mesh", reflect::Json("sandbox.meshes." + name));
        }
    }
    return {};
}

/// The shape's mesh, uploaded under the shape's name.
Result<render::MeshHandle> make_mesh(render::Renderer& renderer,
                                     const assets::AssetHandle<geometry::ShapeDef>& shape) {
    auto mesh = geometry::generate(*shape);
    if (!mesh) {
        return std::unexpected(std::move(mesh.error()));
    }
    return renderer.create_mesh(*mesh, shape.name());
}

} // namespace

render::MeshHandle RenderLibrary::find_mesh(std::string_view name) const {
    const auto entry = meshes.find(name);
    return entry != meshes.end() ? entry->second.mesh : render::MeshHandle{};
}

render::MaterialHandle RenderLibrary::find_material(std::string_view name) const {
    const auto entry = materials.find(name);
    return entry != materials.end() ? entry->second.material : render::MaterialHandle{};
}

RenderLibrary create_render_library(render::Renderer& renderer, assets::AssetRegistry& assets) {
    RenderLibrary library;
    usize triangles = 0;
    for (const assets::AssetInfo* info : assets.assets()) {
        if (info->type == "plato.Material") {
            auto def = assets.load_now<render::MaterialDef>(info->id);
            if (!def) {
                PLATO_LOG_ERROR("Material {}: {}", info->name, def.error());
                continue;
            }
            auto material = renderer.create_material(**def, info->name);
            if (!material) {
                PLATO_LOG_ERROR("Material {}: {}", info->name, material.error());
                continue;
            }
            const u32 version = def->version();
            library.materials.emplace(info->name, RenderLibrary::Material{.def = std::move(*def),
                                                                          .material = *material,
                                                                          .version = version});
            continue;
        }
        if (info->type != "plato.Shape") {
            continue;
        }
        auto shape = assets.load_now<geometry::ShapeDef>(info->id);
        if (!shape) {
            PLATO_LOG_ERROR("Shape {}: {}", info->name, shape.error());
            continue;
        }
        auto mesh = make_mesh(renderer, *shape);
        if (!mesh) {
            PLATO_LOG_ERROR("Shape {}: {}", info->name, mesh.error());
            continue;
        }
        triangles += geometry::generate(**shape).value().triangle_count();
        const u32 version = shape->version();
        library.meshes.emplace(
            info->name,
            RenderLibrary::Mesh{.shape = std::move(*shape), .mesh = *mesh, .version = version});
    }
    PLATO_LOG_INFO("{} meshes generated from shapes ({} triangles); {} materials",
                   library.meshes.size(), triangles, library.materials.size());
    return library;
}

usize refresh_render_library(RenderLibrary& library, render::Renderer& renderer) {
    usize replaced = 0;
    for (auto& [name, entry] : library.materials) {
        if (entry.def.version() == entry.version || !entry.def.ready()) {
            continue;
        }
        entry.version = entry.def.version();
        if (auto updated = renderer.update_material(entry.material, *entry.def); !updated) {
            PLATO_LOG_ERROR("Material {} changed, but was kept: {}", name, updated.error());
            continue;
        }
        ++replaced;
        PLATO_LOG_INFO("Material {} updated", name);
    }
    for (auto& [name, entry] : library.meshes) {
        if (entry.shape.version() == entry.version || !entry.shape.ready()) {
            continue;
        }
        entry.version = entry.shape.version();
        auto mesh = make_mesh(renderer, entry.shape);
        if (!mesh) {
            PLATO_LOG_ERROR("Shape {} changed, but its mesh was kept: {}", name, mesh.error());
            continue;
        }
        renderer.destroy_mesh(entry.mesh);
        entry.mesh = *mesh;
        ++replaced;
        PLATO_LOG_INFO("Mesh {} generated again", name);
    }
    return replaced;
}

Result<> register_types(reflect::TypeRegistry& types) {
    for (auto added :
         {types.add<ShipDef>("sandbox.ShipDef", 2), types.add<Velocity>("sandbox.Velocity"),
          types.add<Spin>("sandbox.Spin"), types.add<Model>("sandbox.Model", 2),
          types.add<ShipTuning>("sandbox.ShipTuning"), types.add<Lifetime>("sandbox.Lifetime")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    if (auto added = types.add_migration<ShipDef>(1, ship_def_v1_to_v2); !added) {
        return added;
    }
    return types.add_migration<Model>(1, model_v1_to_v2);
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

void init_world(ecs::World& world, ActionMap actions, SceneServices services,
                RenderLibrary library) {
    world.resources().emplace<ActionMap>(std::move(actions));
    world.resources().emplace<SceneServices>(std::move(services));
    world.resources().emplace<RenderLibrary>(std::move(library));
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

    const RenderLibrary& library = world.resources().get<RenderLibrary>();
    if (!library.meshes.empty()) {
        for (auto [entity, model] : world.registry().view<Model>().each()) {
            if (!library.meshes.contains(model.mesh)) {
                PLATO_LOG_WARN("Scene: no mesh named '{}' (the shapes are in "
                               "assets/sandbox/meshes)",
                               model.mesh);
            }
            if (!model.material.empty() && !library.materials.contains(model.material)) {
                PLATO_LOG_WARN("Scene: no material named '{}' (they are in "
                               "assets/sandbox/materials); the default is used",
                               model.material);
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
