#include "terrain.hpp"

#include <plato/core/log.hpp>
#include <plato/core/profile.hpp>
#include <plato/core/time.hpp>
#include <plato/ecs/hierarchy.hpp>
#include <plato/ecs/transform.hpp>
#include <plato/ecs/world_file.hpp>
#include <plato/reflect/registry.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <utility>

#include "scene.hpp"
#include <imgui.h>

namespace sandbox {

namespace {

/// Patches kept on the GPU for all it matters: 26 KB each, so about 100 MB a planet.
constexpr usize kept_patches = 4096;
/// Freed in lots, so the search for the longest unused is not every frame's.
constexpr usize trimmed_at_once = 256;
/// With this many alive, nothing more is made until some fall out of use.
constexpr usize most_patches = 2 * kept_patches;
/// Taken in each frame: 1.7 MB to upload at most.
constexpr usize taken_a_frame = 64;

/// Where a planet's centre and axes are, in the render frame.
ecs::Transform place_of(const ecs::Registry& registry, const RenderFrame& render_frame,
                        ecs::Entity entity, f64 alpha) {
    // A planet that is itself a frame (its turning surface) is that frame's origin: exact
    // for a camera in it, however far the planet is from everything else.
    const bool own = registry.all_of<ecs::FrameOrigin>(entity);
    const ecs::Entity frame = own ? entity : ecs::frame_of(registry, entity);
    ecs::Transform at;
    if (!own) {
        at = ecs::interpolated_world_transform(registry, entity, alpha);
        at.scale = dvec3(1.0);
    }
    return frame == render_frame.frame
               ? at
               : render_frame.frames.transform(at, frame, render_frame.frame);
}

void free_patches(TerrainPlanet& planet, render::Renderer& renderer) {
    for (const auto& [key, patch] : planet.patches) {
        renderer.destroy_terrain_patch(patch);
    }
    planet.patches.clear();
    planet.tree.reset();
}

/// Uploads a patch that has been made; from the next select() on it can be drawn.
void take_in(TerrainPlanet& planet, render::Renderer& renderer, const terrain::PatchKey& key,
             const terrain::Patch& patch) {
    auto uploaded = renderer.create_terrain_patch(patch.vertices);
    if (!uploaded) {
        PLATO_LOG_ERROR("Terrain patch not uploaded: {}", uploaded.error());
        return;
    }
    planet.patches.insert_or_assign(key, *uploaded);
    planet.tree->insert(key, patch.bounds);
}

/// Makes the planet's ground from its definition as it is now: the surface, and the six
/// whole faces, so there is something to draw at once.
void make_planet(TerrainRendering& rendering, TerrainPlanet& planet, render::Renderer& renderer,
                 terrain::SurfaceLibrary& surfaces, const std::filesystem::path& definition,
                 f64 detail, JobSystem* jobs) {
    const Stopwatch timer;
    const terrain::TerrainDef& def = *planet.def;
    planet.version = planet.def.version();
    auto surface = surfaces.get(planet.name, planet.version, def, definition);
    if (!surface) {
        // The ground there was, if any, stays.
        PLATO_LOG_ERROR("Terrain {}: {}", planet.name, surface.error());
        return;
    }
    free_patches(planet, renderer);
    planet.id = rendering.next_planet++; // patches still being made for the old one are not ours
    planet.surface = std::move(*surface);
    planet.unit = terrain::grid_unit(*planet.surface);
    planet.tree.emplace(terrain::PatchTreeDesc{.size = terrain::patch_size(*planet.surface, 0),
                                               .deepest = terrain::finest_level(def),
                                               .lowest = def.radius + planet.surface->lowest(),
                                               .detail = detail});
    std::array<terrain::Patch, 6> faces;
    auto make = [&](u32 begin, u32 end, u32 /*thread*/) {
        for (u32 face = begin; face < end; ++face) {
            faces[face] =
                terrain::make_patch(*planet.surface, {.face = face, .level = 0, .x = 0, .y = 0});
        }
    };
    if (jobs != nullptr) {
        jobs->parallel_for(6, 1, make);
    } else {
        make(0, 6, 0);
    }
    for (u32 face = 0; face < 6; ++face) {
        take_in(planet, renderer, {.face = face, .level = 0, .x = 0, .y = 0}, faces[face]);
    }
    PLATO_LOG_INFO("Terrain {}: radius {:.4g} m, {} levels, made in {:.1f} ms", planet.name,
                   def.radius, planet.tree->desc().deepest + 1, timer.elapsed_seconds() * 1000.0);
}

/// Starts planets that are new, makes those whose definition has loaded or changed again,
/// and drops those that are gone.
void update_planets(ecs::World& world, TerrainRendering& rendering, render::Renderer& renderer,
                    JobSystem* jobs) {
    const ecs::Registry& registry = world.registry();
    assets::AssetRegistry& assets = *world.resources().get<SceneServices>().assets;
    std::erase_if(rendering.planets, [&](auto& item) {
        const Terrain* wanted =
            registry.valid(item.first) ? registry.try_get<Terrain>(item.first) : nullptr;
        if (wanted != nullptr && wanted->terrain == item.second.name) {
            return false;
        }
        free_patches(item.second, renderer);
        return true;
    });
    for (auto [entity, terrain] : registry.view<Terrain>().each()) {
        auto [entry, added] = rendering.planets.try_emplace(entity);
        TerrainPlanet& planet = entry->second;
        if (added) {
            planet.name = terrain.terrain;
            if (auto def = assets.load<terrain::TerrainDef>(terrain.terrain)) {
                planet.def = std::move(*def);
            } else {
                PLATO_LOG_ERROR("Terrain {}: {}", terrain.terrain, def.error());
            }
        }
        if (planet.def.ready() && planet.def.version() != planet.version) {
            const assets::AssetInfo* info = assets.find(planet.def.id());
            make_planet(
                rendering, planet, renderer, *world.resources().get<SceneServices>().surfaces,
                info != nullptr ? info->path : std::filesystem::path(), terrain.detail, jobs);
        }
        if (planet.tree) {
            planet.tree->set_detail(terrain.detail);
        }
    }
}

void draw_terrain(ecs::World& world, const ecs::SystemContext& context) {
    PLATO_PROFILE_ZONE("Terrain");
    auto& rendering = world.resources().get<TerrainRendering>();
    rendering.views.clear();
    const DrawRequest& request = world.resources().get<DrawRequest>();
    if (request.renderer == nullptr) {
        return;
    }
    render::Renderer& renderer = *request.renderer;
    update_planets(world, rendering, renderer, context.jobs);
    if (rendering.planets.empty()) {
        return;
    }
    if (!rendering.queue) {
        rendering.queue = std::make_unique<terrain::PatchQueue>(context.jobs);
    }
    for (terrain::MadePatch& made : rendering.queue->collect(taken_a_frame)) {
        ++rendering.patches_made;
        rendering.make_ms += made.milliseconds;
        for (auto& [entity, planet] : rendering.planets) {
            if (planet.id == made.owner) {
                take_in(planet, renderer, made.key, made.patch);
            }
        }
    }

    const Stopwatch timer;
    const RenderFrame& render_frame = world.resources().get<RenderFrame>();
    const DebugView& debug = world.resources().get<DebugView>();
    const f64 aspect = static_cast<f64>(request.aspect);
    // A few for every thread: enough to keep them busy until the next frame, and few enough
    // that what is made is still what is most needed.
    const usize in_flight = context.jobs != nullptr ? 6 * usize{context.jobs->thread_count()} : 2;
    for (auto& [entity, planet] : rendering.planets) {
        if (!planet.tree) {
            continue;
        }
        const ecs::Transform at = place_of(world.registry(), render_frame, entity, context.alpha);
        const dquat to_planet = glm::conjugate(at.rotation);
        const terrain::PatchSelection& chosen = planet.tree->select(terrain::Eye::looking(
            to_planet * (request.camera.position - at.position),
            to_planet * request.camera.orientation, request.camera.vertical_fov, aspect));

        for (const terrain::PatchKey& key : chosen.wanted) {
            if (rendering.queue->pending() >= in_flight || planet.tree->size() >= most_patches) {
                break;
            }
            if (!rendering.queue->contains(planet.id, key)) {
                rendering.queue->submit(planet.id, planet.surface, key);
            }
        }
        planet.shown.clear();
        for (const terrain::PatchDraw& draw : chosen.draws) {
            const terrain::PatchTree::Morph morph = planet.tree->morph(draw.key.level);
            planet.shown.push_back({.patch = planet.patches.at(draw.key),
                                    .morph_start = static_cast<f32>(morph.start),
                                    .morph_end = static_cast<f32>(morph.end),
                                    .coarser = draw.coarser,
                                    .finer = draw.finer,
                                    .level = draw.key.level});
        }
        planet.off_screen = chosen.off_screen;
        planet.beyond_horizon = chosen.beyond_horizon;
        planet.deepest = chosen.deepest;
        planet.wanted = chosen.wanted.size();
        if (planet.tree->size() > kept_patches) {
            for (const terrain::PatchKey& key : planet.tree->trim(kept_patches - trimmed_at_once)) {
                renderer.destroy_terrain_patch(planet.patches.at(key));
                planet.patches.erase(key);
            }
        }
        const terrain::TerrainDef& def = planet.surface->def();
        rendering.views.push_back({.patches = planet.shown,
                                   .position = at.position,
                                   .orientation = at.rotation,
                                   .unit = planet.unit,
                                   .steep_color = def.steep_color,
                                   .steep_from = def.steep_from,
                                   .steep_to = def.steep_to,
                                   .show_levels = debug.terrain_levels});
    }
    rendering.select_ms = timer.elapsed_seconds() * 1000.0;
}

} // namespace

Result<> Terrain::validate() const {
    if (!(detail >= terrain::least_detail && detail <= terrain::most_detail)) {
        return fail(ErrorCode::InvalidData, "detail must be {} to {}, not {}",
                    terrain::least_detail, terrain::most_detail, detail);
    }
    return {};
}

Result<> register_terrain_types(reflect::TypeRegistry& types) {
    if (auto added = terrain::register_types(types); !added) {
        return added;
    }
    if (auto added = types.add<Terrain>("sandbox.Terrain"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    return {};
}

Result<> add_terrain_components(ecs::ComponentTypes& components) {
    return components.add<Terrain>();
}

void init_terrain(ecs::World& world) {
    world.resources().emplace<TerrainRendering>();
}

void add_terrain_systems(ecs::Schedule& schedule) {
    schedule.add(ecs::Phase::Extract, "Terrain", draw_terrain);
}

std::optional<GroundNear> ground_near(const ecs::World& world, const dvec3& position, f64 alpha) {
    const auto& rendering = world.resources().get<TerrainRendering>();
    const RenderFrame& render_frame = world.resources().get<RenderFrame>();
    std::optional<GroundNear> nearest;
    for (const auto& [entity, planet] : rendering.planets) {
        if (!planet.surface || !world.alive(entity)) {
            continue;
        }
        const ecs::Transform at = place_of(world.registry(), render_frame, entity, alpha);
        const dvec3 out = position - at.position;
        const f64 distance = glm::length(out);
        if (!(distance > 0.0)) {
            continue;
        }
        const dvec3 up = out / distance;
        const f64 radius = planet.surface->def().radius;
        const f64 altitude =
            distance - radius - planet.surface->height(glm::conjugate(at.rotation) * up);
        if (!nearest || altitude / radius < nearest->altitude / nearest->radius) {
            nearest = GroundNear{.centre = at.position,
                                 .up = up,
                                 .altitude = altitude,
                                 .radius = radius,
                                 .axes = at.rotation};
        }
    }
    return nearest;
}

f64 terrain_radius(const ecs::World& world, ecs::Entity entity) {
    const auto* terrain = world.registry().try_get<Terrain>(entity);
    if (terrain == nullptr) {
        return 0.0;
    }
    assets::AssetRegistry& assets = *world.resources().get<SceneServices>().assets;
    const auto def = assets.load_now<terrain::TerrainDef>(terrain->terrain);
    return def ? (*def)->radius : 0.0;
}

void terrain_ui(ecs::World& world) {
    auto& rendering = world.resources().get<TerrainRendering>();
    if (rendering.planets.empty() || !ImGui::CollapsingHeader("Terrain")) {
        return;
    }
    const auto text = [](const std::string& line) { ImGui::TextUnformatted(line.c_str()); };
    ImGui::Checkbox("show levels", &world.resources().get<DebugView>().terrain_levels);
    text(std::format("{:.2f} ms to choose patches; {} being made", rendering.select_ms,
                     rendering.queue ? rendering.queue->pending() : 0));
    if (rendering.patches_made > 0) {
        text(std::format("{:.2f} ms a patch on a worker ({} made)",
                         rendering.make_ms / static_cast<f64>(rendering.patches_made),
                         rendering.patches_made));
    }
    for (const auto& [entity, planet] : rendering.planets) {
        ImGui::SeparatorText(planet.name.c_str());
        if (!planet.tree) {
            text("not made: see the log");
            continue;
        }
        text(std::format("{} patches drawn, down to level {} of {}", planet.shown.size(),
                         planet.deepest, planet.tree->desc().deepest));
        text(std::format("{} off screen, {} beyond the horizon", planet.off_screen,
                         planet.beyond_horizon));
        text(std::format("{} on the GPU, {} wanted", planet.patches.size(), planet.wanted));
    }
}

} // namespace sandbox
