#include "voxels.hpp"

#include <plato/core/log.hpp>
#include <plato/core/time.hpp>
#include <plato/physics/collision.hpp>
#include <plato/reflect/registry.hpp>
#include <plato/render/debug_draw.hpp>
#include <plato/voxel/generator.hpp>

#include <cmath>
#include <format>
#include <unordered_set>

#include "scene.hpp"
#include <imgui.h>

namespace sandbox {

namespace {

/// How far the cursor reaches into voxel bodies, metres.
constexpr f64 cursor_reach = 400.0;

/// Between world space and a body's voxel units (voxel 0's corner at the entity).
struct BodyFrame {
    ecs::Transform at;
    f64 voxel_size = 1.0;

    [[nodiscard]] dvec3 to_local(const dvec3& world) const {
        return glm::inverse(at.rotation) * (world - at.position) / at.scale / voxel_size;
    }
    [[nodiscard]] dvec3 direction_to_local(const dvec3& world) const {
        return glm::inverse(at.rotation) * world / at.scale / voxel_size;
    }
    [[nodiscard]] dvec3 to_world(const dvec3& local) const {
        return at.position + at.rotation * (local * voxel_size * at.scale);
    }
};

/// The body, interpolated, in the render frame: the frame the cursor's ray is in and
/// instances are drawn in.
BodyFrame frame_of(const ecs::World& world, ecs::Entity entity, const VoxelBody& body, f64 alpha) {
    const ecs::Registry& registry = world.registry();
    return {.at = world.resources().get<RenderFrame>().place(
                registry, entity, ecs::interpolated_world_transform(registry, entity, alpha)),
            .voxel_size = body.volume->voxel_size()};
}

/// The body's voxels, from the definition as it is now. Logs why not, on failure.
std::optional<VoxelBody> generate_body(VoxelRendering& rendering, const std::string& name,
                                       const assets::AssetHandle<voxel::VoxelBodyDef>& def,
                                       JobSystem* jobs) {
    const Stopwatch timer;
    auto volume = voxel::generate_volume(*def, jobs);
    if (!volume) {
        PLATO_LOG_ERROR("Voxel body {}: {}", def.name(), volume.error());
        return std::nullopt;
    }
    rendering.generate_ms = timer.elapsed_seconds() * 1000.0;
    PLATO_LOG_INFO("Voxel body {}: {} chunks, {} solid voxels generated in {:.1f} ms", def.name(),
                   volume->chunk_count(), volume->solid_count(), rendering.generate_ms);
    return VoxelBody{.id = rendering.next_body++,
                     .name = name,
                     .def = def,
                     .version = def.version(),
                     .volume = std::make_shared<voxel::VoxelVolume>(std::move(*volume)),
                     .colors = std::make_shared<const std::vector<vec3>>(def->colors())};
}

/// Generates the voxels of new Voxels entities, and again for changed definitions.
void generate_bodies(ecs::World& world, VoxelRendering& rendering, JobSystem* jobs) {
    ecs::Registry& registry = world.registry();
    // New entities, and those whose Voxels now names another body (the inspector).
    std::vector<ecs::Entity> fresh;
    for (auto [entity, voxels] : registry.view<Voxels>().each()) {
        const auto* body = registry.try_get<VoxelBody>(entity);
        if (body == nullptr || body->name != voxels.body) {
            fresh.push_back(entity);
        }
    }
    const SceneServices& services = world.resources().get<SceneServices>();
    for (const ecs::Entity entity : fresh) {
        // In the background: the loop below generates the voxels once the definition is
        // ready. A definition that fails to load (the registry logs why) keeps its
        // handle, and with hot reload a fixed file loads into it and is generated then.
        const std::string name = registry.get<Voxels>(entity).body;
        VoxelBody body{.name = name};
        if (auto def = services.assets->load<voxel::VoxelBodyDef>(name)) {
            body.def = std::move(*def);
        } else {
            PLATO_LOG_ERROR("Voxel body {}: {}", name, def.error()); // not an asset at all
        }
        // Replacing drops the old id, and with it the old meshes (update_meshes), and
        // the old voxels stop being solid.
        registry.emplace_or_replace<VoxelBody>(entity, std::move(body));
        registry.remove<physics::VoxelCollider>(entity);
    }
    for (auto [entity, body] : registry.view<VoxelBody>().each()) {
        if (!body.def.ready() || body.def.version() == body.version) {
            continue;
        }
        if (auto again = generate_body(rendering, body.name, body.def, jobs)) {
            body = std::move(*again); // a new id: the old meshes are dropped below
            registry.emplace_or_replace<physics::VoxelCollider>(entity, body.volume);
        } else {
            body.version = body.def.version(); // keep the voxels there are
        }
    }
}

/// Finds the voxel under the cursor and carves or builds there.
void use_cursor(ecs::World& world, VoxelRendering& rendering, f64 alpha) {
    rendering.hover.reset();
    const VoxelCursor& cursor = world.resources().get<VoxelCursor>();
    if (!cursor.active) {
        return;
    }
    ecs::Registry& registry = world.registry();
    for (auto [entity, body] : registry.view<VoxelBody>().each()) {
        if (body.volume->chunk_count() == 0) {
            continue;
        }
        const BodyFrame frame = frame_of(world, entity, body, alpha);
        const dvec3 direction = frame.direction_to_local(cursor.direction);
        const f64 voxels_per_metre = glm::length(direction);
        const auto hit = body.volume->raycast(frame.to_local(cursor.origin), direction,
                                              cursor_reach * voxels_per_metre);
        if (!hit) {
            continue;
        }
        const f64 metres = hit->distance / voxels_per_metre;
        if (!rendering.hover || metres < rendering.hover->distance) {
            rendering.hover = VoxelHover{.entity = entity,
                                         .voxel = hit->voxel,
                                         .normal = hit->normal,
                                         .id = hit->id,
                                         .distance = metres};
        }
    }
    if (!rendering.hover || !(cursor.carve || cursor.build)) {
        return;
    }
    const VoxelHover& hover = *rendering.hover;
    VoxelBody& body = registry.get<VoxelBody>(hover.entity);
    // Carve around the voxel hit; build around the empty one in front of its face, with
    // the type that was hit.
    const ivec3 center = cursor.carve ? hover.voxel : hover.voxel + hover.normal;
    const u32 changed = body.volume->fill_sphere(dvec3(center) + 0.5, cursor.brush_radius,
                                                 cursor.carve ? voxel::empty_voxel : hover.id);
    if (changed > 0) {
        ++rendering.edits;
        if (cursor.carve) {
            body.volume->prune(); // chunks carved out entirely go
        }
    }
}

/// Queues the meshing of every changed chunk, shows what has finished and forgets the
/// meshes of bodies that are gone.
void update_meshes(ecs::World& world, VoxelRendering& rendering, render::Renderer& renderer) {
    ecs::Registry& registry = world.registry();
    std::unordered_set<u64> alive;
    for (auto [entity, body] : registry.view<VoxelBody>().each()) {
        if (body.id == 0) {
            continue;
        }
        if (rendering.octrees) {
            continue; // the meshes there are go below
        }
        alive.insert(body.id);
        const bool fresh = !rendering.bodies.contains(body.id);
        VoxelRendering::ChunkMeshes& shown = rendering.bodies[body.id];
        std::vector<ivec3> changed = body.volume->take_dirty();
        if (fresh) {
            // All of them: some may have been taken for the octree.
            changed.clear();
            for (const auto& [chunk, entry] : body.volume->chunks()) {
                changed.push_back(chunk);
            }
        }
        for (const ivec3 chunk : changed) {
            // A neighbour that never held voxels has nothing to mesh or take down.
            if (body.volume->find(chunk) != nullptr || shown.contains(chunk)) {
                rendering.queue->submit(body.id, *body.volume, chunk, body.colors);
            }
        }
    }

    for (voxel::ChunkMesh& done : rendering.queue->collect()) {
        const auto body = rendering.bodies.find(done.owner);
        if (body == rendering.bodies.end()) {
            continue; // gone, or generated again
        }
        VoxelRendering::Shown& shown = body->second[done.chunk];
        if (shown.ticket > done.ticket) {
            continue; // a newer mesh of this chunk is already up
        }
        ++rendering.meshes_made;
        rendering.mesh_ms += done.milliseconds;
        if (!shown.mesh.is_null()) {
            renderer.destroy_mesh(shown.mesh);
        }
        // An empty result keeps its ticket, with no mesh: an older one cannot come back.
        shown = {.mesh = {}, .ticket = done.ticket, .triangles = 0};
        if (done.mesh.indices.empty()) {
            continue;
        }
        const ivec3 c = done.chunk;
        auto mesh = renderer.create_mesh(
            done.mesh, done.meshlets,
            std::format("Voxels {} chunk {} {} {}", done.owner, c.x, c.y, c.z));
        if (!mesh) {
            PLATO_LOG_ERROR("Voxel chunk ({}, {}, {}) not uploaded: {}", c.x, c.y, c.z,
                            mesh.error());
            continue;
        }
        shown.mesh = *mesh;
        shown.triangles = static_cast<u32>(done.mesh.triangle_count());
    }

    std::erase_if(rendering.bodies, [&](auto& item) {
        if (alive.contains(item.first)) {
            return false;
        }
        for (auto& [chunk, shown] : item.second) {
            if (!shown.mesh.is_null()) {
                renderer.destroy_mesh(shown.mesh);
            }
        }
        return true;
    });
}

/// Makes the octrees of bodies that are new or have changed, and forgets those of bodies that
/// are gone.
void update_octrees(ecs::World& world, VoxelRendering& rendering, render::Renderer& renderer,
                    JobSystem* jobs) {
    std::unordered_set<u64> alive;
    if (rendering.octrees) {
        for (auto [entity, body] : world.registry().view<VoxelBody>().each()) {
            if (body.id == 0) {
                continue;
            }
            alive.insert(body.id);
            const bool fresh = !rendering.trees.contains(body.id);
            const std::vector<ivec3> changed = body.volume->take_dirty();
            if (!fresh && changed.empty()) {
                continue;
            }
            const Stopwatch timer;
            VoxelRendering::ShownOctree& shown = rendering.trees[body.id];
            shown.builder.update(*body.volume, changed, *body.colors, jobs);
            renderer.destroy_octree(shown.octree);
            shown.octree = {};
            auto tree = shown.builder.assemble();
            if (!tree) {
                PLATO_LOG_ERROR("Voxel body {}: {}", body.name, tree.error());
                continue;
            }
            rendering.tree_ms += timer.elapsed_seconds() * 1000.0;
            ++rendering.trees_made;
            shown.origin = tree->origin;
            shown.levels = tree->octree.levels;
            shown.nodes = tree->octree.nodes.size();
            if (shown.nodes == 0) {
                continue;
            }
            if (auto octree = renderer.create_octree(tree->octree, body.name)) {
                shown.octree = *octree;
            } else {
                PLATO_LOG_ERROR("Voxel body {} not uploaded: {}", body.name, octree.error());
            }
        }
    }
    std::erase_if(rendering.trees, [&](const auto& item) {
        if (alive.contains(item.first)) {
            return false;
        }
        renderer.destroy_octree(item.second.octree);
        return true;
    });
}

/// An instance per chunk mesh or octree, and the debug outlines.
void show_bodies(ecs::World& world, const VoxelRendering& rendering, f64 alpha) {
    const ecs::Registry& registry = world.registry();
    RenderList& list = world.resources().get<RenderList>();
    const RenderLibrary& library = world.resources().get<RenderLibrary>();
    const DebugView& view = world.resources().get<DebugView>();
    render::DebugDraw& draw = world.resources().get<render::DebugDraw>();
    for (auto [entity, voxels, body] : registry.view<Voxels, VoxelBody>().each()) {
        const BodyFrame frame = frame_of(world, entity, body, alpha);
        const render::MaterialHandle material = library.find_material(voxels.material);
        if (const auto tree = rendering.trees.find(body.id);
            tree != rendering.trees.end() && !tree->second.octree.is_null()) {
            const VoxelRendering::ShownOctree& shown = tree->second;
            list.octrees.push_back({.octree = shown.octree,
                                    .material = material,
                                    .position = frame.to_world(dvec3(shown.origin)),
                                    .orientation = frame.at.rotation,
                                    .scale = frame.at.scale * frame.voxel_size,
                                    .tint = voxels.tint});
            if (view.enabled && view.chunks) {
                const f64 half = std::ldexp(0.5, static_cast<int>(shown.levels));
                draw.box(frame.to_world(dvec3(shown.origin) + half),
                         dvec3(half * frame.voxel_size) * frame.at.scale, frame.at.rotation,
                         render::debug_colors::bounds);
            }
        }
        const auto meshes = rendering.bodies.find(body.id);
        if (meshes == rendering.bodies.end()) {
            continue;
        }
        const f64 chunk_half = 0.5 * voxel::chunk_size;
        for (const auto& [chunk, shown] : meshes->second) {
            if (shown.mesh.is_null()) {
                continue;
            }
            const dvec3 corner(voxel::chunk_origin(chunk));
            list.instances.push_back({.mesh = shown.mesh,
                                      .material = material,
                                      .position = frame.to_world(corner),
                                      .orientation = frame.at.rotation,
                                      .scale = frame.at.scale,
                                      .tint = voxels.tint});
            if (view.enabled && view.chunks) {
                draw.box(frame.to_world(corner + chunk_half),
                         dvec3(chunk_half * body.volume->voxel_size()) * frame.at.scale,
                         frame.at.rotation, render::debug_colors::bounds);
            }
        }
    }
    if (view.enabled && rendering.hover) {
        const VoxelHover& hover = *rendering.hover;
        const auto& body = registry.get<VoxelBody>(hover.entity);
        const BodyFrame frame = frame_of(world, hover.entity, body, alpha);
        const dvec3 half = dvec3(0.5 * body.volume->voxel_size()) * frame.at.scale;
        draw.box(frame.to_world(dvec3(hover.voxel) + 0.5), half * 1.02, frame.at.rotation,
                 render::debug_colors::selection, render::DepthTest::Off);
        // Where a build would go.
        draw.box(frame.to_world(dvec3(hover.voxel + hover.normal) + 0.5), half, frame.at.rotation,
                 vec4(vec3(render::debug_colors::selection), 0.25F), render::DepthTest::Off);
    }
}

void voxel_generation(ecs::World& world, const ecs::SystemContext& context) {
    generate_bodies(world, world.resources().get<VoxelRendering>(), context.jobs);
}

void voxel_bodies(ecs::World& world, const ecs::SystemContext& context) {
    const DrawRequest& request = world.resources().get<DrawRequest>();
    if (request.renderer == nullptr) {
        return;
    }
    VoxelRendering& rendering = world.resources().get<VoxelRendering>();
    if (!rendering.queue) {
        rendering.queue = std::make_unique<voxel::MeshingQueue>(context.jobs);
    }
    use_cursor(world, rendering, context.alpha);
    update_meshes(world, rendering, *request.renderer);
    update_octrees(world, rendering, *request.renderer, context.jobs);
    show_bodies(world, rendering, context.alpha);
}

} // namespace

Result<> register_voxel_types(reflect::TypeRegistry& types) {
    if (auto added = voxel::register_types(types); !added) {
        return added;
    }
    if (auto added = types.add<Voxels>("sandbox.Voxels"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    return {};
}

Result<> add_voxel_components(ecs::ComponentTypes& components) {
    return components.add<Voxels>();
}

void init_voxels(ecs::World& world) {
    world.resources().emplace<VoxelRendering>();
    world.resources().emplace<VoxelCursor>();
}

void add_voxel_generation(ecs::Schedule& schedule) {
    // Loads assets and uses the job system: runs alone (no Access).
    schedule.add(ecs::Phase::Input, "Voxel generation", voxel_generation);
}

void add_voxel_systems(ecs::Schedule& schedule) {
    // Uses the renderer, which is not thread-safe: runs alone (no Access). After
    // "Collect meshes", which empties the RenderList this adds to.
    schedule.add(ecs::Phase::Extract, "Voxel bodies", voxel_bodies);
}

void voxel_stats_ui(ecs::World& world) {
    if (!ImGui::CollapsingHeader("Voxels")) {
        return;
    }
    VoxelRendering& rendering = world.resources().get<VoxelRendering>();
    VoxelCursor& cursor = world.resources().get<VoxelCursor>();
    const ecs::Registry& registry = world.registry();
    usize bodies = 0;
    usize chunks = 0;
    u64 solid = 0;
    usize bytes = 0;
    for (auto [entity, body] : registry.view<VoxelBody>().each()) {
        ++bodies;
        chunks += body.volume->chunk_count();
        solid += body.volume->solid_count();
        bytes += body.volume->memory_bytes();
    }
    usize meshes = 0;
    u64 triangles = 0;
    for (const auto& [id, shown] : rendering.bodies) {
        for (const auto& [chunk, mesh] : shown) {
            meshes += mesh.mesh.is_null() ? 0U : 1U;
            triangles += mesh.triangles;
        }
    }
    const auto text = [](const std::string& line) { ImGui::TextUnformatted(line.c_str()); };
    text(std::format("{} bodies, {} chunks, {} solid voxels", bodies, chunks, solid));
    text(std::format("{:.1f} KiB in palettes ({:.0f} KiB at 2 bytes a voxel)",
                     static_cast<f64>(bytes) / 1024.0,
                     static_cast<f64>(chunks * voxel::chunk_voxels * 2) / 1024.0));
    text(std::format("{} chunk meshes, {} triangles; {} meshing", meshes, triangles,
                     rendering.queue ? rendering.queue->pending() : 0));
    ImGui::Checkbox("draw as octrees", &rendering.octrees);
    ImGui::SetItemTooltip("A sparse octree for each body, and no triangles");
    if (rendering.octrees) {
        usize nodes = 0;
        for (const auto& [id, shown] : rendering.trees) {
            nodes += shown.nodes;
        }
        text(std::format(
            "{} octrees, {} nodes ({:.0f} KiB), {:.2f} ms each ({} made)", rendering.trees.size(),
            nodes, static_cast<f64>(nodes * sizeof(geometry::OctreeNode)) / 1024.0,
            rendering.trees_made > 0 ? rendering.tree_ms / static_cast<f64>(rendering.trees_made)
                                     : 0.0,
            rendering.trees_made));
    }
    if (rendering.meshes_made > 0) {
        text(std::format("{:.2f} ms a chunk ({} meshed), generated in {:.0f} ms",
                         rendering.mesh_ms / static_cast<f64>(rendering.meshes_made),
                         rendering.meshes_made, rendering.generate_ms));
    }
    const f64 min_radius = 0.5;
    const f64 max_radius = 8.0;
    ImGui::SliderScalar("brush (voxels)", ImGuiDataType_Double, &cursor.brush_radius, &min_radius,
                        &max_radius, "%.1f");
    const VoxelBody* hovered = rendering.hover && registry.valid(rendering.hover->entity)
                                   ? registry.try_get<VoxelBody>(rendering.hover->entity)
                                   : nullptr;
    if (hovered != nullptr) {
        const VoxelHover& hover = *rendering.hover;
        const VoxelBody& body = *hovered;
        std::string_view type = "?";
        if (body.def.ready() && hover.id >= 1 && hover.id <= body.def->types.size()) {
            type = body.def->types[hover.id - 1U].name;
        }
        text(std::format("mouse on {} ({}, {}, {}), {:.1f} m away", type, hover.voxel.x,
                         hover.voxel.y, hover.voxel.z, hover.distance));
    }
    text(std::format("left click carves, middle click or G builds ({} edits)", rendering.edits));
}

} // namespace sandbox
