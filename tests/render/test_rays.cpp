// Shadows and reflections by tracing rays, and voxels drawn from octrees, on a real (headless)
// device: compared with the same things done the other way. Without ray queries, only the octrees.
#include <plato/geometry/primitives.hpp>
#include <plato/platform/os.hpp>
#include <plato/render/camera.hpp>
#include <plato/render/shader_library.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/descriptors.hpp>
#include <plato/rhi/shader.hpp>
#include <plato/voxel/mesher.hpp>
#include <plato/voxel/octree_builder.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "cull_pass.hpp" // engine/render/src: internal to plato::render
#include "gpu.hpp"
#include "lit_set.hpp"
#include "octree_pass.hpp"
#include "ray_scene.hpp"
#include "shadow_pass.hpp"
#include "stage.hpp"

using namespace plato;
using namespace plato::render;
using namespace plato::test;

namespace {

constexpr VkExtent2D picture{.width = 320, .height = 240};
constexpr f32 aspect = 4.0F / 3.0F;
constexpr VkFormat color_format = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat depth_format = VK_FORMAT_D32_SFLOAT;

struct Picture {
    std::vector<u8> pixels;
    u32 cascades = 0;
    u32 traced = 0; ///< instances

    [[nodiscard]] ivec3 at(ivec2 p) const {
        const usize i = (static_cast<usize>(p.y) * picture.width + static_cast<usize>(p.x)) * 4;
        return {pixels[i], pixels[i + 1], pixels[i + 2]};
    }
    /// How many pixels are further apart than `most` in a colour.
    [[nodiscard]] u32 differing(const Picture& other, int most = 24) const {
        u32 count = 0;
        for (i32 y = 0; y < static_cast<i32>(picture.height); ++y) {
            for (i32 x = 0; x < static_cast<i32>(picture.width); ++x) {
                const ivec3 apart = glm::abs(at({x, y}) - other.at({x, y}));
                count += std::max({apart.x, apart.y, apart.z}) > most ? 1U : 0U;
            }
        }
        return count;
    }
};

/// From above and the side, looking at the middle.
Camera camera_at(const dvec3& position, const dvec3& target) {
    Camera camera;
    camera.position = position;
    FreeFlyController controller;
    controller.look_at(camera, target);
    return camera;
}

ivec2 pixel_of(const Camera& camera, const dvec3& point) {
    const vec4 clip = camera.projection(aspect) * camera.view_rotation() *
                      vec4(vec3(point - camera.position), 1.0F);
    const vec2 at = (vec2(clip) / clip.w * 0.5F + 0.5F) *
                    vec2(static_cast<f32>(picture.width), static_cast<f32>(picture.height));
    return ivec2(glm::floor(at));
}

/// The device, and all that draws with it.
struct Studio {
    rhi::Device device;
    ShaderLibrary shaders;
    rhi::StagingUploader uploader;
    Stage stage;
    OctreeStore octrees;
    CullPass cull;
    SkinPass skins;
    MeshPass meshes;
    ShadowPass shadows;
    OctreePass voxels;
    std::optional<RayScene> rays;
    rhi::Image sky; ///< a cube, black
    rhi::Sampler sampler;
    std::optional<LitSet> lit;
    rhi::DescriptorPool sets;
    MaterialHandle floor;
    bool sky_ready = false;

    explicit Studio(rhi::Device&& on)
        : device(std::move(on))
        , shaders(std::move(ShaderLibrary::create(device, {.hot_reload = false}).value()))
        , uploader(device)
        , stage(device, uploader)
        , cull(std::move(CullPass::create(device, shaders).value()))
        , skins(std::move(SkinPass::create(device, shaders).value()))
        , meshes(std::move(MeshPass::create(device, shaders, color_format, depth_format).value()))
        , shadows(std::move(ShadowPass::create(device, shaders, 1024).value()))
        , voxels(std::move(
              OctreePass::create(device, shaders, color_format, depth_format, ShadowPass::format)
                  .value())) {
        if (device.ray_query()) {
            rays.emplace(device);
        }
        auto cube = rhi::Image::create(
            device, {.name = "Sky",
                     .extent = {.width = 4, .height = 4},
                     .format = VK_FORMAT_R16G16B16A16_SFLOAT,
                     .usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                     .layers = 6,
                     .cube = true});
        REQUIRE(cube);
        sky = std::move(*cube);
        sampler = std::move(rhi::Sampler::create(device, {.name = "Sky"}).value());
        lit.emplace(std::move(
            LitSet::create(device, shadows.map(), {sky.view(), sampler.handle()}).value()));
        const VkDescriptorPoolSize size{.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                        .descriptorCount = 4};
        sets = std::move(
            rhi::DescriptorPool::create(device, "Pass sets", 4, std::span(&size, 1)).value());
        floor = stage.add_lit_material({.shading = "lambert"});
    }

    OctreeHandle add_octree(const geometry::Octree& octree) {
        const auto bytes = std::as_bytes(std::span(octree.nodes));
        const auto range = stage.heap.allocate(bytes.size(), PackedMesh::alignment);
        REQUIRE(range);
        REQUIRE(uploader.upload(stage.heap.page(range->page), bytes, range->offset));
        return octrees.emplace(
            GpuOctree{.range = *range, .levels = octree.levels, .name = "Octree"});
    }

    void clear_sky(VkCommandBuffer cmd) {
        const auto change = [&](VkImageLayout from, VkImageLayout to) {
            VkImageMemoryBarrier2 barrier{};
            barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
            barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
            barrier.oldLayout = from;
            barrier.newLayout = to;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = sky.handle();
            barrier.subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                        .baseMipLevel = 0,
                                        .levelCount = 1,
                                        .baseArrayLayer = 0,
                                        .layerCount = 6};
            VkDependencyInfo dependency{};
            dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            dependency.imageMemoryBarrierCount = 1;
            dependency.pImageMemoryBarriers = &barrier;
            vkCmdPipelineBarrier2(cmd, &dependency);
        };
        change(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        const VkClearColorValue black{};
        const VkImageSubresourceRange all{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                          .baseMipLevel = 0,
                                          .levelCount = 1,
                                          .baseArrayLayer = 0,
                                          .layerCount = 6};
        vkCmdClearColorImage(cmd, sky.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1,
                             &all);
        change(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }

    /// One frame, as the renderer draws it.
    Picture draw(const FrameView& view) {
        const Commands commands(device);
        const MeshAssets assets{.meshes = stage.meshes,
                                .materials = stage.materials,
                                .textures = stage.textures,
                                .default_material = stage.plain,
                                .skins = &skins};
        for (const GpuMaterialEntry& material : stage.materials.values()) {
            REQUIRE(meshes.ensure_pipeline(material.key, color_format, depth_format));
        }
        auto out = rhi::Buffer::create(device, {.name = "Pixels",
                                                .size = u64{picture.width} * picture.height * 4,
                                                .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                .memory = rhi::MemoryUsage::Readback});
        REQUIRE(out);
        rhi::DeletionQueue deletions;
        rhi::Buffer mesh_data;
        rhi::Buffer octree_data;
        rhi::Buffer ray_data;
        const bool tracing = rays && view.rays.any();
        VkDeviceAddress traced = 0;
        if (tracing) {
            traced = rays->begin(view, picture, ray_data, deletions, 0).value();
        }
        const CascadeSet cascades = tracing && view.rays.shadows
                                        ? CascadeSet{}
                                        : fit_cascades(view.camera, aspect, view.lighting, 1024);
        const FrameLight light{.cascades = cascades, .shadow_map_size = 1024, .rays = traced};
        const auto views = cull.begin(view, picture, cascades, deletions, 0);
        REQUIRE(views);
        skins.begin(deletions, 0);
        REQUIRE(meshes.prepare(picture, view, assets, light, *views, mesh_data));
        REQUIRE(voxels.prepare(picture, view, octrees, assets, make_frame(view, picture, light),
                               octree_data));

        const VkCommandBuffer cmd = commands.begin();
        if (!uploader.empty()) {
            uploader.record(cmd, deletions, 1);
        }
        if (!sky_ready) {
            clear_sky(cmd);
            sky_ready = true;
        }
        RenderGraph graph(device);
        graph.begin();
        AccessState out_state;
        const GraphBuffer pixels = graph.import_buffer("Pixels", out_state);
        const GraphImage color =
            graph.create_image({.name = "Colour", .extent = picture, .format = color_format});
        const GraphImage depth = graph.create_image({.name = "Depth",
                                                     .extent = picture,
                                                     .format = depth_format,
                                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT});
        skins.add_to(graph);
        REQUIRE(cull.add_first(graph, meshes.to_cull(), cascades.count, deletions, 0, &skins));
        if (tracing) {
            REQUIRE(rays->add(view, meshes, stage.meshes));
            REQUIRE(rays->add(voxels));
            REQUIRE(rays->add_to(graph, &skins));
        }
        const GraphImage map =
            shadows.add_to(graph, cascades, meshes, &cull, stage.heap, &skins, &voxels);
        RenderPass& scene = graph.add_pass("Scene")
                                .color(color, vec4(0.0F, 0.0F, 0.0F, 1.0F))
                                .depth(depth, 0.0F)
                                .uses(map, Use::FragmentSampled)
                                .uses(cull.draws(), Use::IndirectRead);
        skins.read_by(scene, Use::VertexRead);
        if (tracing) {
            rays->read_by(scene);
        }
        scene.record([&](const PassContext& pass) {
            const MeshSets with{.lit = lit->handle(), .textures = stage.table.set()};
            voxels.record(pass.cmd, with);
            meshes.record(pass.cmd, meshes.opaque(), cull.first(), stage.heap, with);
            meshes.record(pass.cmd, meshes.blended(), cull.blended(), stage.heap, with);
        });
        graph.add_pass("Copy")
            .uses(color, Use::CopySource)
            .uses(pixels, Use::CopyTarget)
            .record([&](const PassContext& pass) { copy_out(pass, color, *out, 0, picture); });
        graph.finish(pixels, Use::HostRead);
        const auto done = graph.execute(cmd, nullptr, deletions, 0, &sets);
        REQUIRE_MESSAGE(done, (done ? "" : done.error().message));
        commands.submit(cmd);
        device.wait_idle();
        deletions.flush();
        sets.reset();
        Picture drawn{.pixels = std::vector<u8>(u64{picture.width} * picture.height * 4),
                      .cascades = cascades.count,
                      .traced = tracing ? rays->instances() : 0};
        std::memcpy(drawn.pixels.data(), out->mapped().data(), drawn.pixels.size());
        return drawn;
    }
};

/// Null, with a message, if there is nothing to draw with.
std::unique_ptr<Studio> make_studio() {
    if (!std::filesystem::exists(executable_directory() / "shaders" / "voxels_rays.spv")) {
        MESSAGE("no compiled shaders (no Vulkan SDK): skipped");
        return nullptr;
    }
    auto device =
        rhi::Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return nullptr;
    }
    return std::make_unique<Studio>(std::move(*device));
}

/// Only the sun, straight from `from`.
FrameView lit_view(const dvec3& eye, const vec3& from) {
    FrameView view;
    view.camera = camera_at(eye, dvec3(0.0));
    view.lighting = {.sun_direction = from,
                     .sun_color = vec3(1.0F),
                     .fill_color = vec3(0.0F),
                     .ambient = vec3(0.05F)};
    view.lighting.shadows.enabled = true;
    view.lighting.shadows.distance = 40.0F;
    view.culling.hidden = false; // one frame has no last one
    return view;
}

constexpr Rays all_rays{.shadows = true, .reflections = true};

} // namespace

TEST_CASE("rays: what the view asks for, as the shaders take it") {
    FrameView view;
    view.camera.vertical_fov = glm::radians(90.0);
    view.sky.sun_diameter = 2.0F;
    view.rays = {.shadows = true, .shadow_samples = 1000, .max_roughness = 7.0F};
    view.lighting.shadows.enabled = true;
    view.lighting.shadows.caster_reach = 123.0F;
    GpuRays rays = make_rays(view, 100);
    CHECK(rays.flags == (GpuRays::shadows | GpuRays::sun_blocked));
    CHECK(rays.shadow.x == static_cast<f32>(most_ray_samples));
    CHECK(rays.shadow.y == 123.0F);
    CHECK(rays.shadow.z == doctest::Approx(glm::radians(1.0)));
    CHECK(rays.shadow.w == doctest::Approx(0.02));
    CHECK(rays.reflection.y == 1.0F);

    // The sun as a ball: as large as it looks from here.
    view.space.sun = {.position = dvec3(0.0, 0.0, 20.0), .radius = 1.0};
    view.lighting.shadows.enabled = false;
    view.rays = {.reflections = true, .reflection_samples = 0};
    rays = make_rays(view, 100);
    CHECK(rays.flags == GpuRays::reflections);
    CHECK(rays.shadow.z == doctest::Approx(std::asin(0.05)));
    CHECK(rays.reflection.x == 1.0F);
}

TEST_CASE("shaders with rays need them, and take the same data") {
    const auto shaders = executable_directory() / "shaders";
    if (!std::filesystem::exists(shaders / "voxels_rays.spv")) {
        MESSAGE("no compiled shaders (no Vulkan SDK): skipped");
        return;
    }
    for (const char* name : {"mesh", "terrain", "voxels"}) {
        CAPTURE(name);
        const auto plain = rhi::load_spirv(shaders / (std::string(name) + ".spv"));
        const auto rays = rhi::load_spirv(shaders / (std::string(name) + "_rays.spv"));
        REQUIRE(plain);
        REQUIRE(rays);
        // OpCapability: two words, right after the five of the header.
        const auto needs = [](const std::vector<u32>& code, u32 capability) {
            for (usize i = 5; i + 1 < code.size() && (code[i] & 0xFFFFU) == 17; i += 2) {
                if (code[i + 1] == capability) {
                    return true;
                }
            }
            return false;
        };
        constexpr u32 ray_query = 4472;
        CHECK_FALSE(needs(*plain, ray_query));
        CHECK(needs(*rays, ray_query));
        const auto a = rhi::reflect_spirv(*plain);
        const auto b = rhi::reflect_spirv(*rays);
        REQUIRE(a);
        REQUIRE(b);
        CHECK(a->push_constants.size == b->push_constants.size);
        // LitSet's two. What reflections meet may have textures: two more. Terrain has none, and
        // mirrors only the sky.
        const std::string_view which(name);
        CHECK(a->bindings.size() == (which == "mesh" ? 4U : 2U));
        CHECK(b->bindings.size() == (which == "terrain" ? 2U : 4U));
        if (which == "voxels") {
            CHECK(a->push_constants.size == sizeof(OctreeConstants));
        }
    }
}

TEST_CASE("the sun's shadows by rays fall where those of the shadow map do") {
    const auto studio = make_studio();
    if (!studio) {
        return;
    }
    Studio& s = *studio;
    const MeshHandle box = s.stage.add_mesh(geometry::make_box(vec3(1.0F), vec3(1.0F)));
    MeshData bar = geometry::make_box(vec3(1.0F), vec3(1.0F));
    for (const Vertex& v : bar.vertices) {
        static_cast<void>(v);
        bar.skin.push_back({.joints = {0, 0, 0, 0}, .weights = {255, 0, 0, 0}});
    }
    const MeshHandle jointed = s.stage.add_mesh(std::move(bar));
    const std::array<mat4, 1> up{glm::translate(mat4(1.0F), vec3(0.0F, 2.0F, 0.0F))};
    const std::vector<MeshInstance> instances{
        {.mesh = box,
         .material = s.floor,
         .position = {0.0, -0.5, 0.0},
         .scale = {12.0, 1.0, 12.0}},
        {.mesh = box, .material = s.floor, .position = {-2.0, 2.0, 0.0}},
        // Modelled on the floor, moved up by its joint.
        {.mesh = jointed, .material = s.floor, .position = {2.0, 0.0, 0.0}, .joints = up},
        // Mirrored, and one that casts none.
        {.mesh = box, .material = s.floor, .position = {0.0, 2.0, 2.5}, .scale = {-1.0, 1.0, 1.0}},
        {.mesh = box, .material = s.floor, .position = {0.0, 2.0, -2.5}, .cast_shadows = false}};
    const dvec3 eye(3.0, 9.0, 7.0);
    FrameView view = lit_view(eye, vec3(0.0F, 1.0F, 0.0F));
    view.meshes = instances;
    const Picture map = s.draw(view);
    CHECK(map.cascades > 0);
    const auto shaded = [&](const Picture& drawn, const dvec3& on_floor) {
        return drawn.at(pixel_of(view.camera, on_floor)).x < 100;
    };
    // Under each, but not under the one that casts none, nor in the open.
    const auto check = [&](const Picture& drawn) {
        CHECK(shaded(drawn, {-2.0, 0.0, 0.0}));
        CHECK(shaded(drawn, {2.0, 0.0, 0.0}));
        CHECK(shaded(drawn, {0.0, 0.0, 2.4}));
        CHECK_FALSE(shaded(drawn, {0.0, 0.0, -2.1}));
        CHECK_FALSE(shaded(drawn, {-3.5, 0.0, 0.0}));
        CHECK_FALSE(shaded(drawn, {0.0, 0.0, 0.0}));
    };
    check(map);
    if (s.rays) {
        view.rays = {.shadows = true};
        const Picture rays = s.draw(view);
        CHECK(rays.cascades == 0);
        CHECK(rays.traced == instances.size());
        check(rays);
        const u32 off = rays.differing(map);
        MESSAGE("with rays, " << off << " pixels differ");
        CHECK(off < 600);                 // edges
        CHECK(s.rays->structures() == 1); // the box; the jointed mesh has one each frame
        // Kept from frame to frame, until nothing asks for them.
        const u64 bytes = s.rays->bytes();
        CHECK(s.draw(view).differing(rays, 0) == 0);
        CHECK(s.rays->builds() == 1);
        CHECK(s.rays->bytes() == bytes);
        rhi::DeletionQueue deletions;
        s.rays->release(deletions, 0);
        CHECK(s.rays->structures() == 0);
        deletions.flush();
        CHECK(s.rays->bytes() == 0);
        CHECK(s.draw(view).differing(rays, 0) == 0);
        s.rays.reset();
    } else {
        MESSAGE("no ray queries: only the shadow map");
    }
    CHECK(s.device.validation_counts().errors == 0);
}

TEST_CASE("a mirror shows what is around it") {
    const auto studio = make_studio();
    if (!studio) {
        return;
    }
    Studio& s = *studio;
    if (!s.rays) {
        MESSAGE("Skipped: no ray queries");
        return;
    }
    const MeshHandle box = s.stage.add_mesh(geometry::make_box(vec3(1.0F), vec3(1.0F)));
    const MaterialHandle mirror =
        s.stage.add_lit_material({.shading = "pbr", .roughness = 0.0F, .metallic = 1.0F});
    const MaterialHandle red = s.stage.add_material({.base_color = {1.0F, 0.0F, 0.0F}});
    voxel::VoxelVolume volume(1.0);
    volume.fill_box({0, 0, 0}, {7, 7, 7}, 1);
    voxel::OctreeBuilder builder;
    builder.update(volume, {}, std::vector<vec3>{vec3(0.0F), vec3(0.0F, 0.0F, 1.0F)});
    const OctreeHandle blue = s.add_octree(builder.assemble().value().octree);
    const std::vector<MeshInstance> instances{
        {.mesh = box, .material = mirror, .position = {0.0, -0.5, 0.0}, .scale = {12.0, 1.0, 12.0}},
        {.mesh = box, .material = red, .position = {-2.0, 2.0, 0.0}}};
    // A cube as large, made of voxels.
    const std::vector<OctreeInstance> octrees{{.octree = blue,
                                               .material = s.stage.plain,
                                               .position = {1.5, 1.5, -0.5},
                                               .scale = dvec3(0.125)}};
    FrameView view = lit_view({0.0, 5.0, 9.0}, vec3(0.0F, 1.0F, 0.0F));
    view.meshes = instances;
    view.octrees = octrees;
    // Where the camera's image in the mirror sees the middles of their near sides.
    const auto mirrored = [&](const dvec3& point) {
        const dvec3 image(point.x, -point.y, point.z);
        const dvec3 eye = view.camera.position;
        const f64 t = eye.y / (eye.y - image.y);
        return pixel_of(view.camera, eye + (image - eye) * t);
    };
    const ivec2 red_at = mirrored({-2.0, 2.0, 0.5});
    const ivec2 blue_at = mirrored({2.0, 2.0, 0.5});
    const Picture without = s.draw(view);
    CHECK(without.at(red_at).x < 40);
    CHECK(without.at(blue_at).z < 40);
    view.rays = {.reflections = true};
    const Picture with = s.draw(view);
    CHECK(with.cascades > 0); // shadows go on coming from the map
    CHECK(with.at(red_at).x > 200);
    CHECK(with.at(red_at).z < 40);
    CHECK(with.at(blue_at).z > 200);
    CHECK(with.at(blue_at).x < 40);
    // What is seen directly is as before.
    CHECK(with.at(pixel_of(view.camera, {-2.0, 2.0, 0.5})) ==
          without.at(pixel_of(view.camera, {-2.0, 2.0, 0.5})));
    // Too rough: only the sky.
    view.rays.max_roughness = 0.0F;
    CHECK(s.draw(view).differing(without, 2) == 0);
    s.rays.reset();
    CHECK(s.device.validation_counts().errors == 0);
}

TEST_CASE("an octree looks like the mesh of its voxels, shadows and all") {
    const auto studio = make_studio();
    if (!studio) {
        return;
    }
    Studio& s = *studio;
    // Lumps with a hole, in several chunks, turned and stretched.
    voxel::VoxelVolume volume(1.0);
    volume.fill_sphere({0.0, 0.0, 0.0}, 14.0, 1);
    volume.fill_sphere({9.0, 6.0, 9.0}, 8.0, 2);
    volume.fill_sphere({-6.0, 8.0, 5.0}, 7.0, voxel::empty_voxel);
    const std::vector<vec3> colors{vec3(0.0F), vec3(0.8F, 0.5F, 0.3F), vec3(0.3F, 0.6F, 0.8F)};
    const dquat turned = glm::normalize(dquat(0.9, 0.2, 0.3, 0.1));
    const dvec3 middle(0.0, 2.5, 0.0);
    const dvec3 scale(0.15, 0.12, 0.15);

    const MeshHandle box = s.stage.add_mesh(geometry::make_box(vec3(1.0F), vec3(1.0F)));
    const std::vector<MeshInstance> only_floor{{.mesh = box,
                                                .material = s.floor,
                                                .position = {0.0, -0.5, 0.0},
                                                .scale = {12.0, 1.0, 12.0}}};
    std::vector<MeshInstance> as_meshes = only_floor;
    for (const auto& [chunk, entry] : volume.chunks()) {
        MeshData mesh =
            voxel::greedy_mesh(voxel::ChunkNeighborhood::gather(volume, chunk), colors, 1.0);
        if (mesh.indices.empty()) {
            continue;
        }
        const dvec3 corner(voxel::chunk_origin(chunk));
        as_meshes.push_back({.mesh = s.stage.add_mesh(std::move(mesh)),
                             .material = s.floor,
                             .position = middle + turned * (corner * scale),
                             .orientation = turned,
                             .scale = scale});
    }
    CHECK(as_meshes.size() > 5);
    voxel::OctreeBuilder builder;
    builder.update(volume, {}, colors);
    const voxel::VolumeOctree tree = builder.assemble().value();
    const std::vector<OctreeInstance> as_octree{
        {.octree = s.add_octree(tree.octree),
         .material = s.floor,
         .position = middle + turned * (dvec3(tree.origin) * scale),
         .orientation = turned,
         .scale = scale}};

    std::vector<Rays> ways{{}};
    if (s.rays) {
        ways.push_back(all_rays);
    }
    for (const Rays& rays : ways) {
        CAPTURE(rays.shadows);
        FrameView view = lit_view({4.0, 7.0, 6.0}, vec3(0.4F, 1.0F, 0.3F));
        view.detail_pixels = 0.0F; // voxel by voxel
        view.rays = rays;
        view.meshes = only_floor;
        const Picture empty = s.draw(view);
        view.meshes = as_meshes;
        const Picture meshes = s.draw(view);
        view.meshes = only_floor;
        view.octrees = as_octree;
        const Picture octree = s.draw(view);
        const u32 seen = meshes.differing(empty);
        const u32 off = octree.differing(meshes);
        MESSAGE(off << " of " << seen << " pixels differ, rays " << rays.shadows);
        CHECK(seen > 8000);
        CHECK(off < seen / 50);
        // Stopping at what is as small as a pixel shows only there.
        view.detail_pixels = 1.0F;
        CHECK(s.draw(view).differing(octree) < seen / 50);

        // From within its box, in the hollow; and mirrored.
        view.detail_pixels = 0.0F;
        view.camera = camera_at(middle + turned * (dvec3(-6.0, 8.0, 5.0) * scale), middle);
        const Picture octree_inside = s.draw(view);
        view.meshes = as_meshes;
        view.octrees = {};
        CHECK(s.draw(view).differing(octree_inside) < 1500);
    }
    s.rays.reset();
    CHECK(s.device.validation_counts().errors == 0);
}
