#include "scene.hpp"

#include <plato/astro/ephemeris_components.hpp>
#include <plato/cook/cook.hpp>
#include <plato/core/jobs.hpp>
#include <plato/core/log.hpp>
#include <plato/ecs/commands.hpp>
#include <plato/ecs/events.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/types.hpp>
#include <plato/physics/bodies.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/sim/cluster.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include "damage.hpp"
#include "effects.hpp"
#include "landing.hpp"
#include "orbit_lab.hpp"
#include "orbits.hpp"
#include "particles.hpp"
#include "terrain.hpp"
#include "tour.hpp"
#include "voxels.hpp"

namespace sandbox {

namespace {

// --- Input ---------------------------------------------------------------------------

void ship_controls(ecs::World& world, const ecs::SystemContext&) {
    const ActionMap& actions = world.resources().get<ActionMap>();
    const InputFocus& focus = world.resources().get<InputFocus>();
    const bool piloting = focus.piloted != ecs::null_entity; // the keys fly a craft
    // Edges become commands, read once by the next tick; held input is sampled, so
    // every tick this frame reads the same value.
    if (!piloting && actions.pressed(boost_action)) {
        ecs::send_event(world, ShipCommand::Boost);
    }
    if (!piloting && actions.pressed(reset_action)) {
        ecs::send_event(world, ShipCommand::Reset);
    }
    dvec3 thrust(static_cast<f64>(actions.value(thrust_x_action)),
                 static_cast<f64>(actions.value(thrust_y_action)), 0.0);
    if (focus.camera_flying || piloting) {
        thrust = dvec3(0.0);
    }
    if (glm::length(thrust) > 1.0) {
        thrust = glm::normalize(thrust);
    }
    for (auto [entity, controls] : world.registry().view<ShipControls>().each()) {
        controls.thrust = thrust;
    }
}

/// The keys fly the piloted craft, in its own axes (forward is -z).
void craft_controls(ecs::World& world, const ecs::SystemContext&) {
    const InputFocus& focus = world.resources().get<InputFocus>();
    ecs::Registry& registry = world.registry();
    if (focus.piloted == ecs::null_entity || !registry.valid(focus.piloted)) {
        return;
    }
    auto* controls = registry.try_get<physics::CraftControls>(focus.piloted);
    if (controls == nullptr) {
        return;
    }
    const ActionMap& actions = world.resources().get<ActionMap>();
    if (actions.pressed(craft_undock_action)) {
        if (auto* port = registry.try_get<physics::DockingPort>(focus.piloted)) {
            port->undock = !port->joint.empty();
            if (port->joint.empty()) {
                PLATO_LOG_INFO("Not docked: nothing to undock from");
            }
        }
    }
    if (actions.pressed(craft_assist_action)) {
        controls->assist_translation = !controls->assist_translation;
        PLATO_LOG_INFO("Flight assist {} the craft's velocity",
                       controls->assist_translation ? "holds" : "no longer holds");
    }
    const auto value = [&](ActionId action) {
        return focus.camera_flying ? 0.0 : static_cast<f64>(actions.value(action));
    };
    controls->translate =
        dvec3(value(craft_x_action), value(craft_y_action), -value(craft_z_action));
    controls->rotate =
        dvec3(value(craft_pitch_action), value(craft_yaw_action), value(craft_roll_action));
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

// --- PostSim -------------------------------------------------------------------------

/// Samples every Traced entity's world position into its trail; a ship reset clears
/// every trail (the ship jumped: the old path would join the new one).
void record_traces(ecs::World& world, const ecs::SystemContext& context) {
    const ecs::Registry& registry = world.registry();
    bool reset = false;
    for (const ShipCommand command : ecs::read_events<ShipCommand>(world, context)) {
        reset = reset || command == ShipCommand::Reset;
    }
    for (auto [entity, traced, transform] : registry.view<Traced, ecs::WorldTransform>().each()) {
        auto* history = world.registry().try_get<TraceHistory>(entity);
        if (history == nullptr) {
            TraceHistory added{.trail = render::Trail(traced.points, traced.spacing),
                               .frame = ecs::frame_of(registry, entity)};
            added.trail.add(transform.value.position);
            context.commands().emplace<TraceHistory>(entity, std::move(added));
            continue;
        }
        if (history->trail.capacity() != traced.points ||
            history->trail.min_spacing() != traced.spacing) {
            // Edited (in the inspector): start a trail with the new settings.
            history->trail = render::Trail(traced.points, traced.spacing);
        } else if (reset || history->frame != ecs::frame_of(registry, entity)) {
            history->trail.clear(); // it jumped, or is measured from somewhere else now
        }
        history->frame = ecs::frame_of(registry, entity);
        history->trail.add(transform.value.position);
    }
}

// --- Extract and Render --------------------------------------------------------------

/// Draws what DebugView asks for into the world's DebugDraw, at interpolated positions.
void debug_shapes(ecs::World& world, const ecs::SystemContext& context) {
    const DebugView& view = world.resources().get<DebugView>();
    if (!view.enabled) {
        return;
    }
    render::DebugDraw& draw = world.resources().get<render::DebugDraw>();
    const RenderLibrary& library = world.resources().get<RenderLibrary>();
    const RenderFrame& render_frame = world.resources().get<RenderFrame>();
    const ecs::Registry& registry = world.registry();
    // Where an entity is drawn: interpolated, in the render frame.
    const auto shown = [&](ecs::Entity entity) {
        return render_frame.place(
            registry, entity, ecs::interpolated_world_transform(registry, entity, context.alpha));
    };
    namespace colors = render::debug_colors;

    if (view.grid) {
        // The ship flies in the plane z = 0 of its frame: 1 m cells, 10 m majors,
        // following the ship.
        for (auto [entity, ship] : registry.view<Ship>().each()) {
            const dvec3 at =
                ecs::interpolated_world_transform(registry, entity, context.alpha).position;
            const dvec3 center(std::round(at.x / 10.0) * 10.0, std::round(at.y / 10.0) * 10.0, 0.0);
            const ecs::Transform pose = render_frame.pose_of(registry, entity);
            draw.grid(ecs::transform_point(pose, center), pose.rotation * dvec3(1, 0, 0),
                      pose.rotation * dvec3(0, 1, 0), 1.0, 40, colors::grid, 10);
        }
    }
    if (view.vectors) {
        for (auto [entity, ship, controls, velocity] :
             registry.view<Ship, ShipControls, Velocity>().each()) {
            const dvec3 at = shown(entity).position;
            const dquat turn = render_frame.pose_of(registry, entity).rotation;
            draw.vector(at, turn * velocity.linear, 1.0, colors::velocity); // a second ahead
            draw.vector(at, turn * (controls.thrust * (ship.max_thrust / ship.mass)), 1.0,
                        colors::acceleration); // the velocity it gains in a second
        }
    }
    if (view.trails) {
        for (auto [entity, traced, history] : registry.view<Traced, TraceHistory>().each()) {
            const vec4 color(traced.color, 0.9F);
            // Recorded in the entity's frame: drawn where that frame is now.
            const ecs::Transform pose = render_frame.pose_of(registry, entity);
            draw.trail(history.trail, color, pose.rotation, pose.position);
            if (!history.trail.empty()) { // join the newest sample to where it is shown
                draw.line(ecs::transform_point(pose, history.trail.newest()),
                          shown(entity).position, color);
            }
        }
    }
    if (view.bounds || view.axes) {
        for (auto [entity, model] : registry.view<Model>().each()) {
            const auto mesh = library.meshes.find(model.mesh);
            if (mesh == library.meshes.end()) {
                continue;
            }
            const ecs::Transform at = shown(entity);
            const dvec3 scale3 = glm::abs(at.scale);
            const f64 scale = std::max({scale3.x, scale3.y, scale3.z});
            const f64 radius = static_cast<f64>(mesh->second.radius) * scale;
            if (view.bounds) {
                draw.sphere(at.position, radius, colors::bounds, 24);
            }
            if (view.axes) {
                draw.axes(at.position, at.rotation, radius * 1.5);
            }
        }
    }
}

/// Where in `clip` an entity is, `now` simulated seconds in.
f32 clip_time(const geometry::AnimationClip& clip, const Animated& animated, f64 now) {
    const auto duration = static_cast<f64>(clip.duration);
    if (!(duration > 0.0)) {
        return 0.0F;
    }
    const f64 at = std::fmod(animated.start + now * animated.speed, duration);
    return static_cast<f32>(at < 0.0 ? at + duration : at);
}

void collect_meshes(ecs::World& world, const ecs::SystemContext& context) {
    RenderList& list = world.resources().get<RenderList>();
    auto& instances = list.instances;
    instances.clear();
    list.octrees.clear();
    list.joints.clear();
    struct Moving {
        usize instance;
        usize first;
        usize count;
    };
    std::vector<Moving> moving;
    // What is shown is between the last two ticks, and so is the time.
    const f64 now = context.time - (1.0 - context.alpha) * context.normal_dt;
    const RenderLibrary& library = world.resources().get<RenderLibrary>();
    const RenderFrame& render_frame = world.resources().get<RenderFrame>();
    const DrawRequest& request = world.resources().get<DrawRequest>();
    const ecs::Registry& registry = world.registry();
    for (auto [entity, model, latest] : registry.view<Model, ecs::WorldTransform>().each()) {
        const auto named = library.meshes.find(model.mesh);
        if (named == library.meshes.end()) {
            continue; // an unknown mesh name draws nothing (load_scene warns about it)
        }
        const render::MeshHandle mesh = named->second.mesh;
        if (const geometry::Rig* rig = named->second.rig.get(); rig != nullptr) {
            const auto* animated = registry.try_get<Animated>(entity);
            const geometry::AnimationClip* clip =
                animated != nullptr ? rig->find_clip(animated->clip) : nullptr;
            const usize first = list.joints.size();
            const usize count = rig->skeleton.joints.size();
            list.joints.resize(first + count);
            geometry::sample(rig->skeleton, clip,
                             clip != nullptr ? clip_time(*clip, *animated, now) : 0.0F,
                             std::span(list.joints).subspan(first));
            moving.push_back({.instance = instances.size(), .first = first, .count = count});
        }
        const ecs::Transform shown = render_frame.place(
            registry, entity, ecs::interpolated_world_transform(registry, entity, context.alpha));
        f64 grown = 1.0;
        if (model.min_pixels > 0.0) {
            const f64 distance = glm::length(shown.position - request.camera.position);
            const f64 pixels = std::max({std::abs(shown.scale.x), std::abs(shown.scale.y),
                                         std::abs(shown.scale.z)}) *
                               request.lines /
                               (2.0 * std::tan(request.camera.vertical_fov / 2.0) * distance);
            grown = std::max(1.0, model.min_pixels / pixels);
        }
        instances.push_back({.mesh = mesh,
                             .material = library.find_material(model.material),
                             .position = shown.position,
                             .orientation = shown.rotation,
                             .scale = shown.scale * grown,
                             .tint = model.tint});
    }
    for (const Moving& m : moving) { // now that the joints stay where they are
        instances[m.instance].joints = std::span(list.joints).subspan(m.first, m.count);
    }
}

/// The stars of the sky's catalogue, if it names one, read again when its file changes.
void read_star_catalog(DrawRequest& request, assets::AssetRegistry& assets) {
    const std::string& name = request.sky.star_catalog;
    if (name.empty() || name == request.star_catalog_failed) {
        return;
    }
    if (!request.star_catalog.valid() || request.star_catalog.name() != name) {
        auto loaded = assets.load_now<render::StarCatalogDef>(name);
        if (!loaded) {
            PLATO_LOG_ERROR("Star catalogue {}: {}", name, loaded.error());
            request.star_catalog_failed = name;
            return;
        }
        request.star_catalog = std::move(*loaded);
        request.star_catalog_read = 0;
    }
    if (request.star_catalog.ready() &&
        request.star_catalog_read != request.star_catalog.version()) {
        request.star_catalog_read = request.star_catalog.version();
        request.stars = render::stars_of(*request.star_catalog);
        ++request.stars_version;
        PLATO_LOG_INFO("Star catalogue {}: {} stars ({})", name, request.stars.size(),
                       request.star_catalog->credit);
    }
}

/// Lights the scene from its SunLight, if it has one, as seen from the camera.
void light_from_sun(const ecs::World& world, DrawRequest& request, f64 alpha) {
    const ecs::Registry& registry = world.registry();
    const RenderFrame& render_frame = world.resources().get<RenderFrame>();
    for (auto [entity, light, latest] : registry.view<SunLight, ecs::WorldTransform>().each()) {
        if (!light.enabled) {
            continue;
        }
        const ecs::Transform shown = render_frame.place(
            registry, entity, ecs::interpolated_world_transform(registry, entity, alpha));
        const dvec3 to_sun = shown.position - request.camera.position;
        const f64 distance = glm::length(to_sun);
        const auto* source = registry.try_get<sim::GravitySource>(entity);
        if (!(distance > 0.0)) {
            return;
        }
        // The Environment's light is in the world's axes, and so is this.
        request.lighting.sun_direction = vec3(
            render_frame.frames.direction(to_sun / distance, render_frame.frame, ecs::null_entity));
        if (source != nullptr && source->radius > 0.0) {
            request.sky.sun_diameter = static_cast<f32>(
                glm::degrees(2.0 * std::asin(std::min(source->radius / distance, 1.0))));
        }
        return;
    }
}

void apply_environment(ecs::World& world, const ecs::SystemContext& context) {
    DrawRequest& request = world.resources().get<DrawRequest>();
    request.lighting = {};
    request.sky = {};
    request.film = {};
    SceneServices& services = world.resources().get<SceneServices>();
    const auto environments = world.registry().view<Environment>();
    if (const ecs::Entity first = environments.front(); first != ecs::null_entity) {
        auto& def = environments.get<Environment>(first).def;
        if (!def.handle.valid() && def.name != request.environment_failed) {
            // At once, so the first frame already has the scene's sky (no flash of the
            // default one, and no second bake).
            if (auto resolved = def.resolve_now(*services.assets); !resolved) {
                // Once per name, not every frame.
                PLATO_LOG_ERROR("Environment {}: {}", def.name, resolved.error());
                request.environment_failed = def.name;
            }
        }
        if (def.handle.ready()) {
            request.lighting = def.handle->lighting;
            request.sky = def.handle->sky;
            request.film = def.handle->film;
        }
    }
    read_star_catalog(request, *services.assets);
    light_from_sun(world, request, context.alpha);
    const DebugView& debug = world.resources().get<DebugView>();
    request.lighting.shadows.enabled = request.lighting.shadows.enabled && debug.shadows;
    request.lighting.shadows.show_cascades =
        request.lighting.shadows.show_cascades || debug.cascades;
}

void draw(ecs::World& world, const ecs::SystemContext& /*context*/) {
    DrawRequest& request = world.resources().get<DrawRequest>();
    request.error.reset();
    if (request.renderer == nullptr) {
        return;
    }
    const auto drawn = request.renderer->draw(
        {.camera = request.camera,
         .meshes = world.resources().get<RenderList>().instances,
         .octrees = world.resources().get<RenderList>().octrees,
         .lighting = request.lighting,
         .sky = request.sky,
         .sky_orientation = request.sky_orientation,
         .stars = request.stars,
         .stars_version = request.sky.star_catalog.empty() ? 0 : request.stars_version,
         .terrain = world.resources().get<TerrainRendering>().views,
         .particles = world.resources().get<ParticleClouds>().views,
         .space = world.resources().get<SpaceEffects>().view(),
         .debug = &world.resources().get<render::DebugDraw>(),
         .culling = world.resources().get<DebugView>().culling,
         .rays = world.resources().get<DebugView>().rays,
         .detail_pixels = world.resources().get<DebugView>().detail_pixels,
         .film = request.film,
         .seconds = request.seconds,
         .fade = request.fade,
         .overlay = request.overlay});
    // Immediate mode: what was drawn this frame is forgotten.
    world.resources().get<render::DebugDraw>().clear();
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

/// The shape's mesh, uploaded under the shape's name; `radius` gets its bounding radius.
Result<render::MeshHandle> make_mesh(render::Renderer& renderer,
                                     const assets::AssetHandle<geometry::ShapeDef>& shape,
                                     f32& radius, usize& triangles) {
    auto mesh = geometry::generate(*shape);
    if (!mesh) {
        return std::unexpected(std::move(mesh.error()));
    }
    radius = geometry::bounds(*mesh).radius;
    triangles = mesh->triangle_count();
    return renderer.create_mesh(*mesh, shape.name());
}

/// Has the library look at `source`, which `name` is made from.
void watch_source(RenderLibrary& library, const std::filesystem::path& source,
                  const std::string& name) {
    const auto [owners, first] = library.source_owners.try_emplace(source);
    owners->second.insert(name);
    if (first) {
        library.sources.watch_file(source);
    }
}

/// A cooked texture's pixels: cooked first if stale (with cooking.cook). Any thread's.
Result<cook::LoadedTexture> read_texture(const MeshCooking& cooking, const std::string& name,
                                         const texture::TextureDef& def,
                                         const std::filesystem::path& definition,
                                         const texture::TextureSupport& support) {
    const std::filesystem::path cooked = cook::cooked_texture_path(cooking.cooked_dir, name);
    if (cooking.cook) {
        return cook::load_or_cook(def, definition, cooked, support);
    }
    auto read = texture::read_texture_file(cooked, support);
    if (!read) {
        return fail(read.error().code, "{} (run plato-cook, or drop --cooked-only)",
                    read.error().message);
    }
    return cook::LoadedTexture{.texture = std::move(*read), .cooked = false};
}

/// The textures `def` names. One there is none of is logged and left out.
render::MaterialTextures textures_of(const RenderLibrary& library, const std::string& material,
                                     const render::MaterialDef& def) {
    const auto find = [&](const std::string& name) {
        if (name.empty()) {
            return render::TextureHandle{};
        }
        const auto entry = library.textures.find(name);
        if (entry == library.textures.end()) {
            PLATO_LOG_WARN("Material {}: no texture named '{}'", material, name);
            return render::TextureHandle{};
        }
        return entry->second.texture;
    };
    return {.base_color = find(def.base_color_texture),
            .normal = find(def.normal_texture),
            .surface = find(def.surface_texture),
            .emissive = find(def.emissive_texture)};
}

/// Every plato.Texture there is: read, and cooked if stale, on all threads.
void load_textures(RenderLibrary& library, render::Renderer& renderer,
                   assets::AssetRegistry& assets, JobSystem& jobs) {
    struct Loading {
        std::string name;
        std::filesystem::path definition;
        assets::AssetHandle<texture::TextureDef> def;
        Result<cook::LoadedTexture> loaded = cook::LoadedTexture{};
    };
    std::vector<Loading> loading;
    for (const assets::AssetInfo* info : assets.assets()) {
        if (info->type != "plato.Texture") {
            continue;
        }
        auto def = assets.load_now<texture::TextureDef>(info->id);
        if (!def) {
            PLATO_LOG_ERROR("Texture {}: {}", info->name, def.error());
            continue;
        }
        loading.push_back({.name = info->name, .definition = info->path, .def = std::move(*def)});
    }
    const texture::TextureSupport support = renderer.texture_support();
    jobs.parallel_for(static_cast<u32>(loading.size()), 1, [&](u32 begin, u32 end, u32) {
        for (u32 i = begin; i < end; ++i) {
            Loading& one = loading[i];
            one.loaded = read_texture(library.cooking, one.name, *one.def, one.definition, support);
        }
    });
    for (Loading& one : loading) {
        if (!one.loaded) {
            PLATO_LOG_ERROR("Texture {}: {}", one.name, one.loaded.error());
            continue;
        }
        auto texture = renderer.create_texture(one.loaded->texture, one.name);
        if (!texture) {
            PLATO_LOG_ERROR("Texture {}: {}", one.name, texture.error());
            continue;
        }
        library.cooked += one.loaded->cooked ? 1U : 0U;
        if (library.cooking.watch) {
            watch_source(library, cook::source_path(*one.def, one.definition), one.name);
        }
        const u32 version = one.def.version();
        library.textures.emplace(one.name, RenderLibrary::Texture{.def = std::move(one.def),
                                                                  .definition = one.definition,
                                                                  .texture = *texture,
                                                                  .version = version});
    }
}

/// The cooked mesh of an imported one: cooked first if stale (with cooking.cook), and
/// its source files watched (with cooking.watch).
Result<render::MeshHandle>
make_imported_mesh(render::Renderer& renderer, RenderLibrary& library, const std::string& name,
                   const geometry::ImportedMeshDef& def, const std::filesystem::path& definition,
                   f32& radius, usize& triangles, std::shared_ptr<const geometry::Rig>& rig) {
    const std::filesystem::path cooked = cook::cooked_path(library.cooking.cooked_dir, name);
    geometry::MeshFile file;
    if (library.cooking.cook) {
        const Stopwatch timer;
        auto loaded = cook::load_or_cook(def, definition, cooked);
        if (!loaded) {
            return std::unexpected(std::move(loaded.error()));
        }
        if (loaded->cooked) {
            ++library.cooked;
            PLATO_LOG_INFO("Mesh {} was stale: cooked from {} in {:.1f} ms", name, def.source,
                           timer.elapsed_seconds() * 1000.0);
        }
        file = std::move(loaded->file);
        if (library.cooking.watch) {
            if (auto sources = cook::source_files(cook::source_path(def, definition))) {
                for (const std::filesystem::path& source : *sources) {
                    watch_source(library, source, name);
                }
            }
        }
    } else {
        auto read = geometry::read_mesh_file(cooked);
        if (!read) {
            return fail(read.error().code, "{} (run plato-cook, or drop --cooked-only)",
                        read.error().message);
        }
        file = std::move(*read);
    }
    radius = file.info.bounds.radius;
    triangles = file.detail.levels.empty() ? file.mesh.triangle_count()
                                           : file.detail.levels.front().index_count / 3;
    rig = file.rig.empty() ? nullptr : std::make_shared<geometry::Rig>(std::move(file.rig));
    return renderer.create_mesh(file.mesh, file.detail, name);
}

} // namespace

ecs::Transform RenderFrame::place(const ecs::Registry& registry, ecs::Entity entity,
                                  const ecs::Transform& shown) const {
    const ecs::Entity from = ecs::frame_of(registry, entity);
    return from == frame ? shown : frames.transform(shown, from, frame);
}

ecs::Transform RenderFrame::pose_of(const ecs::Registry& registry, ecs::Entity entity) const {
    const ecs::Entity from = ecs::frame_of(registry, entity);
    return from == frame ? ecs::Transform{} : frames.pose(from, frame);
}

render::MeshHandle RenderLibrary::find_mesh(std::string_view name) const {
    const auto entry = meshes.find(name);
    return entry != meshes.end() ? entry->second.mesh : render::MeshHandle{};
}

render::MaterialHandle RenderLibrary::find_material(std::string_view name) const {
    const auto entry = materials.find(name);
    return entry != materials.end() ? entry->second.material : render::MaterialHandle{};
}

RenderLibrary create_render_library(render::Renderer& renderer, assets::AssetRegistry& assets,
                                    MeshCooking cooking, JobSystem& jobs) {
    RenderLibrary library;
    library.cooking = std::move(cooking);
    load_textures(library, renderer, assets, jobs); // materials name them
    usize triangles = 0;
    usize imported_triangles = 0;
    for (const assets::AssetInfo* info : assets.assets()) {
        if (info->type == "plato.Material") {
            auto def = assets.load_now<render::MaterialDef>(info->id);
            if (!def) {
                PLATO_LOG_ERROR("Material {}: {}", info->name, def.error());
                continue;
            }
            auto material = renderer.create_material(**def, info->name,
                                                     textures_of(library, info->name, **def));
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
        if (info->type == "plato.ImportedMesh") {
            auto def = assets.load_now<geometry::ImportedMeshDef>(info->id);
            if (!def) {
                PLATO_LOG_ERROR("Imported mesh {}: {}", info->name, def.error());
                continue;
            }
            f32 radius = 0.0F;
            usize count = 0;
            std::shared_ptr<const geometry::Rig> rig;
            auto mesh = make_imported_mesh(renderer, library, info->name, **def, info->path, radius,
                                           count, rig);
            if (!mesh) {
                PLATO_LOG_ERROR("Imported mesh {}: {}", info->name, mesh.error());
                continue;
            }
            imported_triangles += count;
            ++library.imported;
            const u32 version = def->version();
            library.meshes.emplace(info->name, RenderLibrary::Mesh{.shape = {},
                                                                   .imported = std::move(*def),
                                                                   .definition = info->path,
                                                                   .mesh = *mesh,
                                                                   .version = version,
                                                                   .radius = radius,
                                                                   .rig = std::move(rig)});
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
        f32 radius = 0.0F;
        usize count = 0;
        auto mesh = make_mesh(renderer, *shape, radius, count);
        if (!mesh) {
            PLATO_LOG_ERROR("Shape {}: {}", info->name, mesh.error());
            continue;
        }
        triangles += count;
        const u32 version = shape->version();
        library.meshes.emplace(info->name, RenderLibrary::Mesh{.shape = std::move(*shape),
                                                               .imported = {},
                                                               .definition = {},
                                                               .mesh = *mesh,
                                                               .version = version,
                                                               .radius = radius,
                                                               .rig = nullptr});
    }
    PLATO_LOG_INFO("{} meshes generated from shapes ({} triangles), {} cooked ({} triangles, {} "
                   "files cooked now); {} materials, {} textures ({:.1f} MiB)",
                   library.meshes.size() - library.imported, triangles, library.imported,
                   imported_triangles, library.cooked, library.materials.size(),
                   library.textures.size(),
                   static_cast<f64>(renderer.stats().texture_bytes) / (1024.0 * 1024.0));
    return library;
}

usize refresh_render_library(RenderLibrary& library, render::Renderer& renderer) {
    usize replaced = 0;
    // Imported files' sources, as often as the registry checks its files.
    if (library.cooking.watch && library.since_poll.elapsed_seconds() >= 0.25) {
        library.since_poll.reset();
        for (const std::filesystem::path& changed : library.sources.poll()) {
            const auto owners = library.source_owners.find(changed);
            if (owners == library.source_owners.end()) {
                continue;
            }
            for (const std::string& owner : owners->second) {
                if (const auto mesh = library.meshes.find(owner); mesh != library.meshes.end()) {
                    mesh->second.sources_changed = true;
                }
                if (const auto texture = library.textures.find(owner);
                    texture != library.textures.end()) {
                    texture->second.sources_changed = true;
                }
            }
        }
    }
    bool textures_changed = false;
    for (auto& [name, entry] : library.textures) {
        if ((entry.def.version() == entry.version && !entry.sources_changed) ||
            !entry.def.ready()) {
            continue;
        }
        entry.version = entry.def.version();
        entry.sources_changed = false;
        auto loaded = read_texture(library.cooking, name, *entry.def, entry.definition,
                                   renderer.texture_support());
        auto made = loaded ? renderer.create_texture(loaded->texture, name)
                           : Result<render::TextureHandle>(std::unexpected(loaded.error()));
        if (!made) {
            PLATO_LOG_ERROR("Texture {} changed, but was kept: {}", name, made.error());
            continue;
        }
        if (library.cooking.watch) {
            watch_source(library, cook::source_path(*entry.def, entry.definition), name);
        }
        renderer.destroy_texture(entry.texture);
        entry.texture = *made;
        textures_changed = true;
        ++replaced;
        PLATO_LOG_INFO("Texture {} loaded again", name);
    }
    for (auto& [name, entry] : library.materials) {
        if ((entry.def.version() == entry.version && !textures_changed) || !entry.def.ready()) {
            continue;
        }
        const bool edited = entry.def.version() != entry.version;
        entry.version = entry.def.version();
        if (auto updated = renderer.update_material(entry.material, *entry.def,
                                                    textures_of(library, name, *entry.def));
            !updated) {
            PLATO_LOG_ERROR("Material {} changed, but was kept: {}", name, updated.error());
            continue;
        }
        if (edited) {
            ++replaced;
            PLATO_LOG_INFO("Material {} updated", name);
        }
    }
    for (auto& [name, entry] : library.meshes) {
        if (entry.imported.valid()) {
            if ((entry.imported.version() == entry.version && !entry.sources_changed) ||
                !entry.imported.ready()) {
                continue;
            }
            entry.version = entry.imported.version();
            entry.sources_changed = false;
            f32 radius = 0.0F;
            usize triangles = 0;
            std::shared_ptr<const geometry::Rig> rig;
            auto mesh = make_imported_mesh(renderer, library, name, *entry.imported,
                                           entry.definition, radius, triangles, rig);
            if (!mesh) {
                PLATO_LOG_ERROR("Imported mesh {} changed, but was kept: {}", name, mesh.error());
                continue;
            }
            renderer.destroy_mesh(entry.mesh);
            entry.mesh = *mesh;
            entry.radius = radius;
            entry.rig = std::move(rig);
            ++replaced;
            PLATO_LOG_INFO("Mesh {} imported again ({} triangles)", name, triangles);
            continue;
        }
        if (entry.shape.version() == entry.version || !entry.shape.ready()) {
            continue;
        }
        entry.version = entry.shape.version();
        f32 radius = 0.0F;
        usize triangles = 0;
        auto mesh = make_mesh(renderer, entry.shape, radius, triangles);
        if (!mesh) {
            PLATO_LOG_ERROR("Shape {} changed, but its mesh was kept: {}", name, mesh.error());
            continue;
        }
        renderer.destroy_mesh(entry.mesh);
        entry.mesh = *mesh;
        entry.radius = radius;
        ++replaced;
        PLATO_LOG_INFO("Mesh {} generated again", name);
    }
    return replaced;
}

Result<> register_types(reflect::TypeRegistry& types) {
    for (auto added :
         {types.add<ShipDef>("sandbox.ShipDef", 2), types.add<Velocity>("sandbox.Velocity"),
          types.add<Spin>("sandbox.Spin"), types.add<Model>("sandbox.Model", 2),
          types.add<Animated>("sandbox.Animated"), types.add<ShipTuning>("sandbox.ShipTuning"),
          types.add<Lifetime>("sandbox.Lifetime"), types.add<Traced>("sandbox.Traced"),
          types.add<Environment>("sandbox.Environment"), types.add<SunLight>("sandbox.SunLight"),
          types.add<OrbitLine>("sandbox.OrbitLine")}) {
        if (!added) {
            return std::unexpected(std::move(added.error()));
        }
    }
    if (auto added = types.add_migration<ShipDef>(1, ship_def_v1_to_v2); !added) {
        return added;
    }
    if (auto added = types.add_migration<Model>(1, model_v1_to_v2); !added) {
        return added;
    }
    if (auto registered = sim::register_types(types); !registered) {
        return registered;
    }
    if (auto registered = sim::register_scenario_types(types); !registered) {
        return registered;
    }
    if (auto registered = astro::register_types(types); !registered) {
        return registered;
    }
    if (auto registered = physics::register_types(types); !registered) {
        return registered;
    }
    if (auto registered = register_orbit_lab_types(types); !registered) {
        return registered;
    }
    if (auto registered = register_damage_types(types); !registered) {
        return registered;
    }
    if (auto registered = register_tour_types(types); !registered) {
        return registered;
    }
    if (auto registered = register_terrain_types(types); !registered) {
        return registered;
    }
    if (auto registered = register_landing_types(types); !registered) {
        return registered;
    }
    if (auto registered = register_effect_types(types); !registered) {
        return registered;
    }
    return register_voxel_types(types);
}

Result<> add_components(ecs::ComponentTypes& components) {
    for (auto added : {components.add<ecs::Transform>(),
                       components.add<Velocity>(),
                       components.add<Spin>(),
                       components.add<Model>(),
                       components.add<Animated>(),
                       components.add<ShipTuning>(),
                       components.add<Lifetime>(),
                       components.add<Traced>(),
                       components.add<Environment>(),
                       components.add<SunLight>(),
                       components.add<OrbitLine>(),
                       add_voxel_components(components),
                       add_terrain_components(components),
                       sim::add_components(components),
                       sim::add_scenario_components(components),
                       astro::add_components(components),
                       physics::add_components(components),
                       add_orbit_lab_components(components),
                       add_damage_components(components),
                       add_landing_components(components),
                       add_effect_components(components)}) {
        if (!added) {
            return added;
        }
    }
    return {};
}

Result<> Model::validate() const {
    if (!(min_pixels >= 0.0 && min_pixels <= 1000.0)) {
        return fail(ErrorCode::InvalidData, "min_pixels must be 0-1000, not {}", min_pixels);
    }
    return {};
}

Result<> Animated::validate() const {
    if (!(std::abs(speed) <= 1000.0) || !std::isfinite(start)) {
        return fail(ErrorCode::InvalidData, "speed must be within 1000, and start a number");
    }
    return {};
}

Result<> Traced::validate() const {
    if (points < 2 || points > 100'000) {
        return fail(ErrorCode::InvalidData, "points must be 2-100000, not {}", points);
    }
    if (!(spacing >= 0.0)) {
        return fail(ErrorCode::InvalidData, "spacing must not be negative");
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
    world.resources().emplace<RenderFrame>();
    sim::init_frames(world);
    sim::init_gravity(world);
    const SceneServices& shared = world.resources().get<SceneServices>();
    physics::init_physics(world, {.assets = shared.assets, .surfaces = shared.surfaces.get()});
    world.resources().emplace<DrawRequest>();
    world.resources().emplace<DebugView>();
    world.resources().emplace<render::DebugDraw>();
    init_voxels(world);
    init_terrain(world);
    init_damage(world);
    init_effects(world);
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
        if (auto made = sim::apply_initial_clusters(trial, *context.components); !made) {
            return std::unexpected(std::move(made.error()));
        }
        if (auto placed = astro::apply_initial_ephemerides(trial, scene.time, services.kernels,
                                                           services.date);
            !placed) {
            return std::unexpected(std::move(placed.error()));
        }
        if (auto placed = sim::apply_initial_orbits(trial); !placed) {
            return std::unexpected(std::move(placed.error()));
        }
        trial.resources().emplace<SceneServices>(services); // for the terrains
        if (auto placed = place_on_ground(trial); !placed) {
            return std::unexpected(std::move(placed.error()));
        }
        const auto ships = trial.registry().view<ShipTuning>();
        if (ships.size() > 1) {
            return fail(ErrorCode::InvalidData, "the scene can have one ship, not {}",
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
    if (auto made = sim::apply_initial_clusters(world, *context.components); !made) {
        return std::unexpected(std::move(made.error()));
    }
    if (auto placed =
            astro::apply_initial_ephemerides(world, scene.time, services.kernels, services.date);
        !placed) {
        return std::unexpected(std::move(placed.error()));
    }
    sim::place_on_rails(world, scene.time);
    if (auto placed = sim::apply_initial_orbits(world); !placed) {
        return std::unexpected(std::move(placed.error()));
    }
    if (auto placed = place_on_ground(world); !placed) {
        return std::unexpected(std::move(placed.error()));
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
    sim::add_frame_systems(schedule); // after the transform systems: it reads them
    sim::add_rail_systems(schedule);
    sim::add_gravity_systems(schedule);
    add_landing_systems(schedule);
    physics::add_physics_systems(schedule);
    add_voxel_generation(schedule);
    if (scripted) {
        schedule.add(Phase::Input, "Scripted thrust", scripted_thrust,
                     Access().write<ShipControls>());
    } else {
        schedule.add(Phase::Input, "Ship controls", ship_controls,
                     Access()
                         .read_resource<ActionMap, InputFocus>()
                         .send_events<ShipCommand>()
                         .write<ShipControls>());
        schedule.add(
            Phase::Input, "Craft controls", craft_controls,
            Access().read_resource<ActionMap, InputFocus>().write<physics::CraftControls>());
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
    add_damage_systems(schedule);
    add_orbit_lab_systems(schedule, rendering);
    if (rendering) {
        // Trails are for looking at: a headless run does not keep them.
        schedule.add(Phase::PostSim, "Record traces", record_traces,
                     Access()
                         .read<Traced, ecs::WorldTransform, ecs::Hierarchy, ecs::FrameOrigin>()
                         .write<TraceHistory>()
                         .read_events<ShipCommand>());
        schedule.add(Phase::Extract, "Debug shapes", debug_shapes,
                     Access()
                         .read_resource<DebugView, RenderLibrary, RenderFrame>()
                         .read<ecs::Hierarchy, ecs::FrameOrigin>()
                         .write_resource<render::DebugDraw>()
                         .read<Ship, ShipControls, Velocity, Traced, TraceHistory, Model,
                               ecs::WorldTransform, ecs::PreviousWorldTransform>());
        schedule.add(Phase::Extract, "Environment", apply_environment,
                     Access()
                         .write<Environment>() // resolves its asset reference
                         .read<SunLight, sim::GravitySource, ecs::Hierarchy, ecs::FrameOrigin,
                               ecs::WorldTransform, ecs::PreviousWorldTransform>()
                         .read_resource<SceneServices, DebugView, RenderFrame>()
                         .write_resource<DrawRequest>());
        // The renderer is not thread-safe: these two run alone (no Access).
        schedule.add(Phase::Extract, "Collect meshes", collect_meshes);
        add_orbit_drawing(schedule);
        add_particle_systems(schedule);
        add_terrain_systems(schedule);
        add_effect_systems(schedule);
        add_voxel_systems(schedule); // after Collect meshes: it adds to the RenderList
        schedule.add(Phase::Render, "Draw", draw);
    }
}

} // namespace sandbox
