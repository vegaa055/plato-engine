// SPIR-V reflection and pipeline creation, against shaders compiled by the build
// (tests/shaders). Skipped when the build had no shader compiler.
#include <plato/rhi/device.hpp>
#include <plato/rhi/pipeline.hpp>
#include <plato/rhi/shader.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <optional>

using namespace plato;
using namespace plato::rhi;

namespace {

std::optional<std::vector<u32>> test_shader(const char* name) {
    const std::filesystem::path file =
        std::filesystem::path(PLATO_TEST_SHADER_DIR) / (std::string(name) + ".spv");
    auto code = load_spirv(file);
    if (!code) {
        MESSAGE("Skipped: " << code.error().message << " (built without slangc?)");
        return std::nullopt;
    }
    return std::move(*code);
}

} // namespace

TEST_CASE("reflection reads entry points, push constants, bindings and vertex inputs") {
    const auto code = test_shader("reflect_test");
    if (!code) {
        return;
    }
    auto reflected = reflect_spirv(*code);
    REQUIRE(reflected.has_value());
    const ShaderReflection& r = *reflected;

    REQUIRE(r.entry_points.size() == 2);
    REQUIRE(r.find_entry_point("vs_main") != nullptr);
    CHECK(r.find_entry_point("vs_main")->stage == VK_SHADER_STAGE_VERTEX_BIT);
    CHECK(r.find_entry_point(VK_SHADER_STAGE_FRAGMENT_BIT)->name == "fs_main");
    CHECK(r.find_entry_point("main") == nullptr);

    CHECK(r.push_constants.size == 96);
    CHECK(r.push_constants.stages == (VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT));
    REQUIRE(r.push_constants.members.size() == 5);
    CHECK(r.push_constants.members[0].name == "transform");
    CHECK(r.push_constants.members[1].offset == 64);
    CHECK(r.push_constants.members[2].name == "material");
    CHECK(r.push_constants.members[2].offset == 80);
    CHECK(r.push_constants.members[4].offset == 88);
    CHECK(r.push_constants.members[4].size == 8);

    REQUIRE(r.bindings.size() == 3); // sorted by (set, binding)
    CHECK(r.bindings[0].name == "camera");
    CHECK(r.bindings[0].set == 0);
    CHECK(r.bindings[0].binding == 0);
    CHECK(r.bindings[0].type == VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
    CHECK(r.bindings[0].stages == VK_SHADER_STAGE_VERTEX_BIT);
    CHECK(r.bindings[1].binding == 1);
    CHECK(r.bindings[1].type == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    CHECK(r.bindings[1].stages == VK_SHADER_STAGE_FRAGMENT_BIT);
    CHECK(r.bindings[2].set == 1);
    CHECK(r.bindings[2].type == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
    CHECK(r.bindings[2].count == 1);

    REQUIRE(r.vertex_inputs.size() == 2); // built-ins excluded, sorted by location
    CHECK(r.vertex_inputs[0].location == 0);
    CHECK(r.vertex_inputs[0].format == VK_FORMAT_R32G32B32_SFLOAT);
    CHECK(r.vertex_inputs[1].location == 1);
    CHECK(r.vertex_inputs[1].format == VK_FORMAT_R32G32_SFLOAT);
    // Each entry point has its own: the vertex shader's two, the fragment shader none.
    const ShaderEntryPoint* vertex = r.find_entry_point(VK_SHADER_STAGE_VERTEX_BIT);
    const ShaderEntryPoint* fragment = r.find_entry_point(VK_SHADER_STAGE_FRAGMENT_BIT);
    REQUIRE(vertex != nullptr);
    REQUIRE(fragment != nullptr);
    CHECK(vertex->vertex_inputs.size() == 2);
    CHECK(fragment->vertex_inputs.empty());
}

TEST_CASE("a fullscreen-triangle shader has no vertex inputs") {
    const auto code = test_shader("pipeline_test");
    if (!code) {
        return;
    }
    auto reflected = reflect_spirv(*code);
    REQUIRE(reflected.has_value());
    CHECK(reflected->vertex_inputs.empty()); // SV_VertexID is a built-in
    CHECK(reflected->push_constants.size == 32);
    REQUIRE(reflected->bindings.size() == 1);
    CHECK(reflected->bindings[0].set == 1);
}

TEST_CASE("bad SPIR-V is rejected") {
    const std::vector<u32> garbage = {0xDEADBEEF, 1, 2, 3};
    CHECK_FALSE(reflect_spirv(garbage).has_value());
    CHECK_FALSE(reflect_spirv({}).has_value());
    CHECK(load_spirv("no/such/shader.spv").error().code == ErrorCode::NotFound);
}

TEST_CASE("pipelines get their layouts from reflection") {
    const auto reflect_code = test_shader("reflect_test");
    const auto pipeline_code = test_shader("pipeline_test");
    if (!reflect_code || !pipeline_code) {
        return;
    }
    auto device =
        Device::create({.app_name = "Plato tests", .window = nullptr, .validation = true});
    if (!device) {
        MESSAGE("Skipped: " << device.error().message);
        return;
    }

    auto fullscreen = ShaderModule::create(*device, *pipeline_code, "pipeline_test");
    REQUIRE(fullscreen.has_value());
    const ShaderStage stages[] = {{.module = &*fullscreen, .entry_point = "vs_main"},
                                  {.module = &*fullscreen, .entry_point = "fs_main"}};
    const VkFormat formats[] = {VK_FORMAT_B8G8R8A8_SRGB};
    {
        auto pipeline = GraphicsPipeline::create(
            *device, {.name = "Test pipeline", .stages = stages, .color_formats = formats});
        REQUIRE(pipeline.has_value());
        CHECK(pipeline->handle() != VK_NULL_HANDLE);
        CHECK(pipeline->set_layouts().size() == 2); // set 0 exists, empty
        CHECK(pipeline->push_constants().size == 32);
        CHECK(pipeline->push_constants().stages == VK_SHADER_STAGE_FRAGMENT_BIT);
    }

    {
        // A missing entry point is an error.
        const ShaderStage wrong[] = {{.module = &*fullscreen, .entry_point = "main"}};
        auto pipeline = GraphicsPipeline::create(
            *device, {.name = "Wrong", .stages = wrong, .color_formats = formats});
        REQUIRE_FALSE(pipeline.has_value());
        CHECK(pipeline.error().code == ErrorCode::NotFound);
    }
    {
        // Vertex inputs come from a vertex buffer whose layout matches the shader's.
        auto mesh = ShaderModule::create(*device, *reflect_code, "reflect_test");
        REQUIRE(mesh.has_value());
        const ShaderStage mesh_stages[] = {{.module = &*mesh, .entry_point = "vs_main"},
                                           {.module = &*mesh, .entry_point = "fs_main"}};
        auto unlaid = GraphicsPipeline::create(
            *device, {.name = "No layout", .stages = mesh_stages, .color_formats = formats});
        REQUIRE_FALSE(unlaid.has_value());
        CHECK(unlaid.error().code == ErrorCode::InvalidData);

        const VertexAttribute attributes[] = {
            {.location = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0},
            {.location = 1, .format = VK_FORMAT_R32G32_SFLOAT, .offset = 12}};
        auto pipeline = GraphicsPipeline::create(
            *device, {.name = "Mesh",
                      .stages = mesh_stages,
                      .color_formats = formats,
                      .vertex_layout = {.stride = 20, .attributes = attributes},
                      .depth_format = VK_FORMAT_D32_SFLOAT,
                      .cull_mode = VK_CULL_MODE_BACK_BIT});
        REQUIRE(pipeline.has_value());
        CHECK(pipeline->push_constants().size == 96);
    }
    CHECK(device->validation_counts().errors == 0);
}

TEST_CASE("vertex layouts are checked against the shader's inputs") {
    const auto code = test_shader("reflect_test");
    if (!code) {
        return;
    }
    const auto reflected = reflect_spirv(*code);
    REQUIRE(reflected.has_value()); // reads float3 at location 0, float2 at location 1

    const VertexAttribute good[] = {
        {.location = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0},
        {.location = 1, .format = VK_FORMAT_R32G32_SFLOAT, .offset = 12}};
    CHECK(check_vertex_layout(*reflected, {.stride = 20, .attributes = good}).has_value());

    // Extra attributes the shader ignores are fine.
    const VertexAttribute extra[] = {
        {.location = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0},
        {.location = 1, .format = VK_FORMAT_R32G32_SFLOAT, .offset = 12},
        {.location = 2, .format = VK_FORMAT_R32G32B32A32_SFLOAT, .offset = 20}};
    CHECK(check_vertex_layout(*reflected, {.stride = 36, .attributes = extra}).has_value());

    const VertexAttribute missing[] = {
        {.location = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0}};
    const auto no_uv = check_vertex_layout(*reflected, {.stride = 12, .attributes = missing});
    REQUIRE_FALSE(no_uv.has_value());
    CHECK(no_uv.error().code == ErrorCode::InvalidData);

    const VertexAttribute wrong_format[] = {
        {.location = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 0},
        {.location = 1, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = 12}};
    CHECK_FALSE(
        check_vertex_layout(*reflected, {.stride = 24, .attributes = wrong_format}).has_value());

    // An attribute starting past the end of the vertex.
    CHECK_FALSE(check_vertex_layout(*reflected, {.stride = 12, .attributes = good}).has_value());
    // No vertex buffer at all.
    CHECK_FALSE(check_vertex_layout(*reflected, {}).has_value());
}
