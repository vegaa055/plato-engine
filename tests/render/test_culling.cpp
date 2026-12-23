// What is left out of the picture, and that the picture does not show it: the sides of the
// view, the lists of meshlets, and the culling itself on a real (headless) device.
#include <plato/core/random.hpp>
#include <plato/geometry/meshlets.hpp>
#include <plato/geometry/primitives.hpp>
#include <plato/platform/os.hpp>
#include <plato/render/camera.hpp>
#include <plato/render/renderer.hpp>
#include <plato/render/shader_library.hpp>
#include <plato/rhi/buffer_heap.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/descriptors.hpp>
#include <plato/rhi/upload.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <numbers>
#include <vector>

#include "cull_pass.hpp" // engine/render/src: internal to plato::render
#include "gpu.hpp"
#include "mesh_pass.hpp"

using namespace plato;
using namespace plato::render;
using namespace plato::test;

namespace {

constexpr f32 aspect = 16.0F / 9.0F;

Camera looking(const dvec3& position, const dvec3& direction) {
    Camera camera;
    camera.position = position;
    FreeFlyController controller;
    controller.look_at(camera, position + direction);
    return camera;
}

} // namespace

TEST_CASE("the view's planes hold what the projection shows") {
    const Camera camera = looking(dvec3(0.0), dvec3(1.0, -0.4, 2.0));
    const mat4 clip = camera.projection(aspect) * camera.view_rotation();
    const auto planes = view_planes(clip, false);
    for (const vec4& plane : planes) {
        const f32 length = glm::length(vec3(plane));
        CHECK((length == doctest::Approx(1.0F) || plane == vec4(0.0F, 0.0F, 0.0F, 1.0F)));
    }
    Pcg32 random(3);
    u32 shown = 0;
    u32 wrong = 0;
    for (int i = 0; i < 5000; ++i) {
        const vec3 p(dvec3{random.uniform(-50.0, 50.0), random.uniform(-50.0, 50.0),
                           random.uniform(-50.0, 50.0)});
        const vec4 at = clip * vec4(p, 1.0F);
        const f32 edge = 1e-3F * std::abs(at.w);
        const bool in = std::abs(at.x) < at.w - edge && std::abs(at.y) < at.w - edge &&
                        at.z < at.w - edge && at.w > edge;
        const bool held = std::ranges::all_of(
            planes, [&](const vec4& plane) { return glm::dot(vec3(plane), p) + plane.w >= 0.0F; });
        shown += in ? 1U : 0U;
        wrong += in && !held ? 1U : 0U;
        // And no more than that, give or take the edge.
        const bool out = std::abs(at.x) > at.w + edge || std::abs(at.y) > at.w + edge;
        wrong += out && held ? 1U : 0U;
    }
    CHECK(shown > 100);
    CHECK(wrong == 0);
}

TEST_CASE("the depth pyramid's size: whole squares of pixels, down to one texel") {
    const VkExtent2D size = pyramid_size({.width = 1280, .height = 720});
    CHECK(size.width == 1024);
    CHECK(size.height == 512);
    CHECK(pyramid_mips(size) == 11);
    CHECK(pyramid_size({.width = 1, .height = 1}).width == 1);
    CHECK(pyramid_mips({.width = 1, .height = 1}) == 1);
    for (const u32 side : {2U, 3U, 511U, 512U, 513U, 7680U, 16384U}) {
        CAPTURE(side);
        const VkExtent2D of = pyramid_size({.width = side, .height = 5});
        CHECK(of.width * 2 >= side);
        CHECK((of.width & (of.width - 1)) == 0);
        CHECK(pyramid_mips(of) <= DepthPyramid::max_mips);
    }
}

TEST_CASE("meshlet lists: batches of whole groups, runs that follow each other") {
    MeshletList list;
    list.add(1, 0, 0, 10, false);
    list.add(1, 0, 1, 100, true);
    list.add(2, 0, 2, 5, false);  // another pipeline
    list.add(2, 3, 3, 64, false); // another page
    list.add(2, 3, 4, 1, false);
    CHECK(list.meshlets() == 180);
    REQUIRE(list.batches().size() == 3);
    REQUIRE(list.groups().size() == 2 + 1 + 2);
    CHECK(list.batches()[0].first_group == 0);
    CHECK(list.batches()[0].groups == 2);
    CHECK(list.batches()[1].first_group == 2);
    CHECK(list.batches()[1].groups == 1);
    CHECK(list.batches()[2].first_group == 3);
    CHECK(list.batches()[2].groups == 2);
    CHECK(list.batches()[2].page == 3);
    REQUIRE(list.runs().size() == 5);
    CHECK(list.runs()[1].first_slot == 10);
    CHECK(list.runs()[1].count == (100U | GpuMeshletRun::both_sides));
    CHECK(list.runs()[2].first_slot == 128);
    CHECK(list.runs()[4].first_slot == 192 + 64);
    CHECK(list.groups()[0].first_run == 0);
    CHECK(list.groups()[1].first_run == 1); // its slot 64 is the second instance's
    CHECK(list.groups()[2].first_run == 2);
    CHECK(list.groups()[4].first_run == 4);
    CHECK(list.groups()[4].batch == 2);

    // More than a command draws: another one goes on where it stopped.
    list.clear();
    CHECK(list.batches().empty());
    constexpr u32 most = GpuCullBatch::most_groups * GpuCullGroup::slots;
    static_assert(most <= 65535);
    list.add(1, 0, 0, 10, false);
    list.add(1, 0, 7, 2 * most, false);
    REQUIRE(list.batches().size() == 3);
    CHECK(list.batches()[1].groups == GpuCullBatch::most_groups);
    CHECK(list.batches()[2].groups == 1);
    REQUIRE(list.runs().size() == 4);
    u32 next = 0;
    for (const GpuMeshletRun& run : list.runs()) {
        if (run.instance == 7) {
            CHECK(run.first_meshlet == next);
            next += run.count;
        }
    }
    CHECK(next == 2 * most);
}

TEST_CASE("a packed mesh: vertices, meshlets and indices where the shaders look") {
    MeshData mesh = geometry::make_icosphere(vec3(1.0F), 4, vec3(1.0F), geometry::Shading::Smooth);
    const std::vector<geometry::Meshlet> meshlets = geometry::build_meshlets(mesh);
    REQUIRE(meshlets.size() > 1);
    constexpr u64 offset = 4096;
    const PackedMesh packed = pack_mesh(mesh, meshlets, offset);
    CHECK(packed.bytes.size() == packed_size(mesh, meshlets.size()));
    CHECK(packed.meshlets % 16 == 0);
    CHECK(std::memcmp(packed.bytes.data(), mesh.vertices.data(),
                      mesh.vertices.size() * sizeof(Vertex)) == 0);
    u32 wrong = 0;
    for (usize m = 0; m < meshlets.size(); ++m) {
        GpuMeshlet gpu{};
        std::memcpy(&gpu, packed.bytes.data() + packed.meshlets + m * sizeof(gpu), sizeof(gpu));
        CHECK(gpu.sphere == vec4(meshlets[m].centre, meshlets[m].radius));
        CHECK(gpu.index_count == meshlets[m].index_count);
        // Its indices are counted from the page's beginning.
        for (u32 i = 0; i < gpu.index_count; ++i) {
            u32 index = 0;
            std::memcpy(&index, packed.bytes.data() + (gpu.first_index + i) * sizeof(u32) - offset,
                        sizeof(index));
            wrong += index != mesh.indices[meshlets[m].first_index + i] ? 1U : 0U;
        }
    }
    CHECK(wrong == 0);
}

namespace {

constexpr VkExtent2D picture{.width = 320, .height = 180};
constexpr u64 picture_bytes = u64{picture.width} * picture.height * 4;
constexpr u32 frames = 8;

/// A crowd round the middle, some of it behind a wall, drawn without lights.
struct Crowd {
    rhi::BufferHeap heap;
    MeshStore meshes;
    MaterialStore materials;
    MaterialHandle plain;
    std::vector<MeshInstance> instances;

    Crowd(const rhi::Device& device, rhi::StagingUploader& uploader)
        : heap(device, {.name = "Meshes", .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT}) {
        const auto add_mesh = [&](MeshData mesh) {
            const auto meshlets = geometry::build_meshlets(mesh);
            const auto range =
                heap.allocate(packed_size(mesh, meshlets.size()), PackedMesh::alignment);
            REQUIRE(range);
            const PackedMesh packed = pack_mesh(mesh, meshlets, range->offset);
            REQUIRE(uploader.upload(heap.page(range->page), packed.bytes, range->offset));
            return meshes.emplace(GpuMesh{.range = *range,
                                          .record = {.vertices = range->address,
                                                     .meshlets = range->address + packed.meshlets},
                                          .meshlets = static_cast<u32>(meshlets.size()),
                                          .name = "Mesh"});
        };
        const MeshHandle ball = add_mesh(
            geometry::make_icosphere(vec3(1.0F), 4, vec3(1.0F), geometry::Shading::Smooth));
        const MeshHandle box = add_mesh(geometry::make_box(vec3(1.0F), vec3(1.0F)));
        const auto add_material = [&](MaterialDef def) {
            def.shading = "unlit";
            auto entry = make_material(def, "Material");
            REQUIRE(entry);
            return materials.emplace(std::move(*entry));
        };
        plain = add_material({});
        const std::array<MaterialHandle, 3> kinds{plain, add_material({.double_sided = true}),
                                                  add_material({.blend = "additive"})};
        Pcg32 random(5);
        const auto add = [&](MeshHandle mesh, MaterialHandle material, const dvec3& position,
                             const dvec3& scale) {
            instances.push_back(
                {.mesh = mesh,
                 .material = material,
                 .position = position,
                 .orientation =
                     glm::normalize(dquat(random.uniform(-1.0, 1.0), random.uniform(-1.0, 1.0),
                                          random.uniform(-1.0, 1.0), random.uniform(-1.0, 1.0))),
                 .scale = scale,
                 .tint = vec3(dvec3{random.uniform(0.1, 0.5), random.uniform(0.1, 0.5),
                                    random.uniform(0.1, 0.5)})});
        };
        for (u32 i = 0; i < 1500; ++i) {
            const f64 size = random.uniform(0.2, 1.5);
            // Every tenth is mirrored, which turns its triangles round.
            const dvec3 scale(i % 10 == 0 ? -size : size, size * random.uniform(0.3, 1.0), size);
            add(i % 3 == 0 ? box : ball, kinds[i % 8 == 1 ? 1 : (i % 8 == 2 ? 2 : 0)],
                dvec3{random.uniform(-60.0, 60.0), random.uniform(-12.0, 12.0),
                      random.uniform(-60.0, 60.0)},
                scale);
        }
        add(box, plain, dvec3(0.0, 0.0, 10.0), dvec3(14.0));
        add(ball, plain, dvec3(-22.0, 2.0, -4.0), dvec3(9.0));
    }

    /// The camera goes round it, faster than a pyramid of the last frame is right about.
    [[nodiscard]] static Camera camera(u32 frame) {
        const f64 turn = 0.35 * frame;
        const dvec3 at(30.0 * std::sin(turn), 3.0, 30.0 * std::cos(turn));
        return looking(at, dvec3(0.0, 1.0, 0.0) - at);
    }
};

struct Drawn {
    std::vector<u8> pixels; ///< all frames'
    std::vector<RendererStats> stats;
};

Drawn draw(const rhi::Device& device, ShaderLibrary& shaders, const Crowd& crowd,
           const Culling& culling, const Commands& commands, rhi::StagingUploader& uploader) {
    constexpr VkFormat color_format = VK_FORMAT_R8G8B8A8_UNORM;
    constexpr VkFormat depth_format = VK_FORMAT_D32_SFLOAT;
    auto cull = CullPass::create(device, shaders);
    REQUIRE_MESSAGE(cull, (cull ? "" : cull.error().message));
    auto mesh_pass = MeshPass::create(device, shaders, color_format, depth_format);
    REQUIRE_MESSAGE(mesh_pass, (mesh_pass ? "" : mesh_pass.error().message));
    for (const GpuMaterialEntry& material : crowd.materials.values()) {
        REQUIRE(mesh_pass->ensure_pipeline(material.key, color_format, depth_format));
    }
    auto out = rhi::Buffer::create(device, {.name = "Pixels",
                                            .size = frames * picture_bytes,
                                            .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                            .memory = rhi::MemoryUsage::Readback});
    REQUIRE(out);
    AccessState out_state;
    const VkDescriptorPoolSize size{.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                    .descriptorCount = 4};
    auto sets = rhi::DescriptorPool::create(device, "Pass sets", 4, std::span(&size, 1));
    REQUIRE(sets);
    rhi::DeletionQueue deletions;
    RenderGraph graph(device);
    rhi::Buffer frame_buffer;
    CullReadback readback;
    Drawn drawn;
    for (u32 f = 0; f < frames; ++f) {
        FrameView view;
        view.camera = Crowd::camera(f);
        view.meshes = crowd.instances;
        view.culling = culling;
        view.lighting.shadows.distance = 40.0F;
        const f32 wide = static_cast<f32>(picture.width) / static_cast<f32>(picture.height);
        const CascadeSet cascades = fit_cascades(view.camera, wide, view.lighting, 512);
        REQUIRE(cascades.count > 0);
        const auto views = cull->begin(view, picture, cascades, deletions, 0);
        REQUIRE(views);
        REQUIRE(mesh_pass->prepare(picture, view, crowd.meshes, crowd.materials, crowd.plain,
                                   cascades, 512, *views, 0, frame_buffer));
        const VkCommandBuffer cmd = commands.begin();
        if (!uploader.empty()) {
            uploader.record(cmd, deletions, 1);
        }
        graph.begin();
        const GraphBuffer pixels = graph.import_buffer("Pixels", out_state);
        const GraphImage color =
            graph.create_image({.name = "Colour", .extent = picture, .format = color_format});
        const GraphImage depth = graph.create_image({.name = "Depth",
                                                     .extent = picture,
                                                     .format = depth_format,
                                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT});
        REQUIRE(cull->add_first(graph, mesh_pass->to_cull(), cascades.count, deletions, 0));
        const auto record = [&](const PassContext& pass, std::span<const DrawBatch> batches,
                                const IndirectDraws& written) {
            CHECK(mesh_pass->record(pass.cmd, batches, written, crowd.heap, VK_NULL_HANDLE) > 0);
        };
        const bool twice = cull->twice();
        graph.add_pass("Scene")
            .color(color, vec4(0.0F, 0.0F, 0.0F, 1.0F))
            .depth(depth, 0.0F)
            .uses(cull->draws(), Use::IndirectRead)
            .record([&, twice](const PassContext& pass) {
                record(pass, mesh_pass->opaque(), cull->first());
                if (!twice) {
                    record(pass, mesh_pass->blended(), cull->blended());
                }
            });
        if (twice) {
            cull->add_again(graph, depth);
            graph.add_pass("Scene, rest")
                .color(color)
                .depth(depth)
                .uses(cull->draws(), Use::IndirectRead)
                .record([&](const PassContext& pass) {
                    record(pass, mesh_pass->opaque(), cull->again());
                    record(pass, mesh_pass->blended(), cull->blended());
                });
        }
        cull->add_readback(graph, readback);
        graph.add_pass("Copy")
            .uses(color, Use::CopySource)
            .uses(pixels, Use::CopyTarget)
            .record([&, color, f](const PassContext& pass) {
                copy_out(pass, color, *out, f * picture_bytes, picture);
            });
        graph.finish(pixels, Use::HostRead);
        const auto done = graph.execute(cmd, nullptr, deletions, 0, &*sets);
        REQUIRE_MESSAGE(done, (done ? "" : done.error().message));
        commands.submit(cmd);
        device.wait_idle();
        deletions.flush();
        sets->reset();
        RendererStats stats;
        stats.meshlets = mesh_pass->meshlets();
        cull->read(readback, stats);
        drawn.stats.push_back(stats);
    }
    drawn.pixels.resize(frames * picture_bytes);
    std::memcpy(drawn.pixels.data(), out->mapped().data(), drawn.pixels.size());
    return drawn;
}

} // namespace

TEST_CASE("culling on the GPU leaves out much, and the picture is the same") {
    if (!std::filesystem::exists(executable_directory() / "shaders" / "cull.spv")) {
        MESSAGE("no compiled shaders (no Vulkan SDK): skipped");
        return;
    }
    auto device =
        rhi::Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }
    {
        auto shaders = ShaderLibrary::create(*device, {.hot_reload = false});
        REQUIRE(shaders);
        const Commands commands(*device);
        rhi::StagingUploader uploader(*device);
        const Crowd crowd(*device, uploader);
        const auto with = [&](const Culling& culling) {
            return draw(*device, *shaders, crowd, culling, commands, uploader);
        };
        const Drawn all = with({.outside = false, .facing_away = false, .hidden = false});
        for (const RendererStats& stats : all.stats) {
            CHECK(stats.draws == stats.meshlets);
            CHECK(stats.outside + stats.facing_away + stats.hidden == 0);
        }
        // There is something to see, and it moves.
        CHECK(std::ranges::count_if(all.pixels, [](u8 v) { return v != 0 && v != 255; }) >
              static_cast<std::ptrdiff_t>(all.pixels.size() / 8));
        CHECK(std::memcmp(all.pixels.data(), all.pixels.data() + picture_bytes, picture_bytes) !=
              0);

        for (const Culling& culling :
             {Culling{.outside = true, .facing_away = false, .hidden = false},
              Culling{.outside = false, .facing_away = true, .hidden = false},
              Culling{.outside = false, .facing_away = false, .hidden = true}, Culling{}}) {
            CAPTURE(culling.outside);
            CAPTURE(culling.facing_away);
            CAPTURE(culling.hidden);
            const Drawn some = with(culling);
            CHECK(some.pixels == all.pixels);
            for (usize f = 0; f < some.stats.size(); ++f) {
                CAPTURE(f);
                const RendererStats& stats = some.stats[f];
                CHECK(stats.draws + stats.outside + stats.facing_away + stats.hidden ==
                      stats.meshlets);
                CHECK((stats.outside > 100) == culling.outside);
                CHECK((stats.facing_away > 100) == culling.facing_away);
                CHECK((stats.hidden > 100) == culling.hidden);
                CHECK(stats.shadow_draws > 0);
                CHECK(stats.shadow_draws < stats.meshlets * 2);
            }
        }
    }
    CHECK(device->validation_counts().errors == 0);
    CHECK(device->validation_counts().warnings == 0);
}
