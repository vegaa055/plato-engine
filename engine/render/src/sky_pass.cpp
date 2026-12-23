#include "sky_pass.hpp"

#include <plato/core/log.hpp>
#include <plato/core/profile.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/upload.hpp>

#include <cmath>
#include <cstring>
#include <span>

#include "rendering.hpp"

namespace plato::render {
namespace {

bool same_bake(const SkyBakeConstants& a, const SkyBakeConstants& b) noexcept {
    // The face and its size are not settings.
    return a.nebula == b.nebula && a.pole == b.pole && a.params.x == b.params.x &&
           a.params.y == b.params.y;
}

bool same_stars(const StarFieldDesc& a, const StarFieldDesc& b) noexcept {
    return a.seed == b.seed && a.count == b.count && a.galactic_pole == b.galactic_pole &&
           a.band_width == b.band_width && a.galactic_share == b.galactic_share;
}

vec3 unit_or(vec3 v, vec3 fallback) noexcept {
    const f32 length = glm::length(v);
    return length > 1e-6F ? v / length : fallback;
}

/// The camera turned into the sky's axes: the sky and stars are fixed to those, not to
/// the frame the view is in.
Camera sky_camera(const FrameView& view) noexcept {
    Camera camera = view.camera;
    camera.orientation = glm::normalize(view.sky_orientation * camera.orientation);
    return camera;
}

} // namespace

BackgroundConstants make_background_constants(const FrameView& view, vec2 resolution) noexcept {
    const Camera camera = sky_camera(view);
    const Sky& sky = view.sky;
    const f32 aspect = resolution.y > 0.0F ? resolution.x / resolution.y : 1.0F;
    const auto tan_half = static_cast<f32>(std::tan(camera.vertical_fov * 0.5));
    // Directions only: unit vectors are as exact in float as in double.
    return {
        .base_color = vec4(sky.background_color, sky.sun_brightness),
        .camera_right = vec4(vec3(camera.right()) * (tan_half * aspect), 0.0F),
        .camera_up = vec4(vec3(camera.up()) * tan_half, 0.0F),
        .camera_forward = vec4(vec3(camera.forward()), 0.0F),
        .sun_direction = vec4(
            unit_or(vec3(view.sky_orientation * dvec3(view.lighting.sun_direction)), vec3(0, 1, 0)),
            0.0F),
        // The glow is made in the lens, by what gets there.
        .sun_color =
            vec4(view.lighting.sun_color,
                 sky.sun_glow * static_cast<f32>(sun_uncovered(view.camera.position, view.space))),
        .resolution = resolution,
        .pixel_angle = resolution.y > 0.0F ? 2.0F * tan_half / resolution.y : 0.0F,
        .sun_radius = glm::radians(std::max(sky.sun_diameter, 0.0F)) * 0.5F};
}

SkyBakeConstants make_bake_constants(const Sky& sky, u32 face, u32 size) noexcept {
    return {
        .nebula = vec4(sky.nebula_color, sky.nebula_strength),
        .pole = vec4(unit_or(sky.galactic_pole, vec3(0, 1, 0)), std::max(sky.band_width, 0.01F)),
        .params =
            vec4(sky.nebula_scale, sky.milky_way, static_cast<f32>(face), static_cast<f32>(size))};
}

vec3 cube_direction(u32 face, vec2 st) noexcept {
    switch (face) {
    case 0: return {1.0F, -st.y, -st.x};
    case 1: return {-1.0F, -st.y, st.x};
    case 2: return {st.x, 1.0F, st.y};
    case 3: return {st.x, -1.0F, -st.y};
    case 4: return {st.x, -st.y, 1.0F};
    default: return {-st.x, -st.y, -1.0F};
    }
}

u32 cube_face(vec3 d, vec2& st) noexcept {
    // The Vulkan specification's table: the major axis picks the face, the other two
    // give s and t.
    const vec3 a = glm::abs(d);
    if (a.x >= a.y && a.x >= a.z) {
        st = d.x > 0.0F ? vec2(-d.z, -d.y) / a.x : vec2(d.z, -d.y) / a.x;
        return d.x > 0.0F ? 0 : 1;
    }
    if (a.y >= a.z) {
        st = d.y > 0.0F ? vec2(d.x, d.z) / a.y : vec2(d.x, -d.z) / a.y;
        return d.y > 0.0F ? 2 : 3;
    }
    st = d.z > 0.0F ? vec2(d.x, -d.y) / a.z : vec2(-d.x, -d.y) / a.z;
    return d.z > 0.0F ? 4 : 5;
}

SkyPass::SkyPass(const rhi::Device& device, ShaderPipeline background, ShaderPipeline stars,
                 ShaderPipeline bake, ShaderPipeline blur) noexcept
    : device_(&device)
    , background_(std::move(background))
    , stars_(std::move(stars))
    , bake_(std::move(bake))
    , blur_(std::move(blur)) {}

Result<SkyPass> SkyPass::create(const rhi::Device& device, ShaderLibrary& shaders, VkFormat color,
                                VkFormat depth, u32 cube_size) {
    auto background = ShaderPipeline::create(device, shaders,
                                             {.shader = "background",
                                              .name = "Sky",
                                              .push_constant_size = sizeof(BackgroundConstants),
                                              .depth_test = false, // behind everything
                                              .depth_write = false},
                                             color, depth);
    if (!background) {
        return std::unexpected(background.error());
    }
    auto stars = ShaderPipeline::create(device, shaders,
                                        {.shader = "stars",
                                         .name = "Stars",
                                         .push_constant_size = sizeof(StarConstants),
                                         .depth_test = false,
                                         .depth_write = false,
                                         .blend = rhi::BlendMode::Additive},
                                        color, depth);
    if (!stars) {
        return std::unexpected(stars.error());
    }
    auto bake = ShaderPipeline::create(
        device, shaders,
        {.shader = "sky_bake", .name = "Sky bake", .push_constant_size = sizeof(SkyBakeConstants)},
        cube_format, VK_FORMAT_UNDEFINED);
    if (!bake) {
        return std::unexpected(bake.error());
    }
    auto blur = ShaderPipeline::create(device, shaders,
                                       {.shader = "sky_light",
                                        .name = "Sky light",
                                        .push_constant_size = sizeof(SkyLightConstants)},
                                       cube_format, VK_FORMAT_UNDEFINED);
    if (!blur) {
        return std::unexpected(blur.error());
    }
    SkyPass pass(device, std::move(*background), std::move(*stars), std::move(*bake),
                 std::move(*blur));

    auto cube = rhi::Image::create(
        device, {.name = "Sky",
                 .extent = {.width = cube_size, .height = cube_size},
                 .format = cube_format,
                 .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                 .cube = true});
    if (!cube) {
        return std::unexpected(cube.error());
    }
    pass.cube_ = std::move(*cube);
    auto sampler = rhi::Sampler::create(device, {.name = "Sky"});
    if (!sampler) {
        return std::unexpected(sampler.error());
    }
    pass.sampler_ = std::move(*sampler);
    auto light = rhi::Image::create(
        device, {.name = "Sky light",
                 .extent = {.width = light_size, .height = light_size},
                 .format = cube_format,
                 .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                 .cube = true,
                 .mips = light_mips});
    if (!light) {
        return std::unexpected(light.error());
    }
    pass.light_ = std::move(*light);
    auto light_sampler = rhi::Sampler::create(device, {.name = "Sky light", .mips = true});
    if (!light_sampler) {
        return std::unexpected(light_sampler.error());
    }
    pass.light_sampler_ = std::move(*light_sampler);

    // background.slang and sky_light.slang: binding 0 of set 0, a cube map read by the
    // fragment shader.
    const VkDescriptorSetLayoutBinding binding{.binding = 0,
                                               .descriptorType =
                                                   VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                               .descriptorCount = 1,
                                               .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
                                               .pImmutableSamplers = nullptr};
    auto layout = rhi::DescriptorSetLayout::create(device, "Sky set", std::span(&binding, 1));
    if (!layout) {
        return std::unexpected(layout.error());
    }
    pass.set_layout_ = std::move(*layout);
    const VkDescriptorPoolSize size{.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                    .descriptorCount = 1};
    auto pool = rhi::DescriptorPool::create(device, "Sky sets", 1, std::span(&size, 1));
    if (!pool) {
        return std::unexpected(pool.error());
    }
    pass.pool_ = std::move(*pool);
    auto set = pass.pool_.allocate(pass.set_layout_, "Sky");
    if (!set) {
        return std::unexpected(set.error());
    }
    pass.set_ = *set;
    rhi::write_image(device, pass.set_, 0, pass.cube_.view(), pass.sampler_.handle(),
                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return pass;
}

Result<> SkyPass::update_stars(const FrameView& view, rhi::StagingUploader& uploader,
                               rhi::DeletionQueue& deletions, u64 in_use_until) {
    const bool given = view.stars_version != 0;
    const StarFieldDesc desc = starfield_desc(view.sky);
    if (given ? stars_given_ == view.stars_version
              : stars_made_ && same_stars(*stars_made_, desc)) {
        return {};
    }
    PLATO_PROFILE_ZONE("SkyPass::update_stars");
    // Retire the old stars once the frames drawing them are done; remember the new
    // settings even if they fail, so a bad setting is not retried every frame.
    if (star_buffer_) {
        deletions.push(in_use_until, [old = std::move(star_buffer_)]() mutable { old = {}; });
        star_buffer_ = {};
    }
    star_count_ = 0;
    stars_given_ = view.stars_version;
    stars_made_ = given ? std::nullopt : std::optional(desc);
    const std::vector<Star> generated = given ? std::vector<Star>{} : generate_starfield(desc);
    const std::span<const Star> stars = given ? view.stars : std::span<const Star>(generated);
    if (stars.empty()) {
        return {};
    }
    const std::span<const std::byte> bytes = std::as_bytes(stars);
    auto buffer =
        rhi::Buffer::create(*device_, {.name = "Stars",
                                       .size = bytes.size(),
                                       .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                                VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                       .memory = rhi::MemoryUsage::GpuOnly});
    if (!buffer) {
        return std::unexpected(buffer.error());
    }
    if (auto uploaded = uploader.upload(*buffer, bytes); !uploaded) {
        return std::unexpected(uploaded.error());
    }
    star_buffer_ = std::move(*buffer);
    star_count_ = static_cast<u32>(stars.size());
    return {};
}

SkyPass::Maps SkyPass::add_to(RenderGraph& graph, const Sky& sky) {
    const Maps maps{.sky = graph.import_image("Sky", cube_, cube_state_),
                    .light = graph.import_image("Sky light", light_, light_state_)};
    const u32 size = cube_.extent().width;
    const SkyBakeConstants wanted = make_bake_constants(sky, 0, size);
    const VkPipeline bake = bake_.pipeline().handle();
    const VkPipeline blur = blur_.pipeline().handle();
    const bool baked = baked_ && same_bake(*baked_, wanted) && baked_with_ == bake;
    if (!baked) {
        graph.add_pass("Sky bake")
            .uses(maps.sky, Use::ColorAttachment, Before::Discard)
            .record([this, &sky, size](const PassContext& pass) {
                PLATO_PROFILE_ZONE("SkyPass bake");
                const rhi::GraphicsPipeline& pipeline = bake_.pipeline();
                for (u32 face = 0; face < 6; ++face) {
                    begin_rendering(pass.cmd, cube_.extent(), cube_.layer_view(face),
                                    VK_NULL_HANDLE, VK_ATTACHMENT_LOAD_OP_DONT_CARE);
                    vkCmdBindPipeline(pass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
                    const SkyBakeConstants constants = make_bake_constants(sky, face, size);
                    pipeline.push(pass.cmd, &constants, sizeof(constants));
                    vkCmdDraw(pass.cmd, 3, 1, 0, 0);
                    vkCmdEndRendering(pass.cmd);
                }
            });
        baked_ = wanted;
        baked_with_ = bake;
        ++bakes_;
    }
    if (!baked || blurred_with_ != blur) {
        graph.add_pass("Sky light")
            .uses(maps.sky, Use::FragmentSampled)
            .uses(maps.light, Use::ColorAttachment, Before::Discard)
            .record([this](const PassContext& pass) {
                PLATO_PROFILE_ZONE("SkyPass light");
                const rhi::GraphicsPipeline& pipeline = blur_.pipeline();
                for (u32 mip = 0; mip < light_mips; ++mip) {
                    const VkExtent2D extent{.width = light_size >> mip,
                                            .height = light_size >> mip};
                    for (u32 face = 0; face < 6; ++face) {
                        begin_rendering(pass.cmd, extent, light_.layer_view(face, mip),
                                        VK_NULL_HANDLE, VK_ATTACHMENT_LOAD_OP_DONT_CARE);
                        vkCmdBindPipeline(pass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                          pipeline.handle());
                        pipeline.bind_set(pass.cmd, 0, set_);
                        const SkyLightConstants constants{
                            .face = static_cast<f32>(face),
                            .size = static_cast<f32>(extent.width),
                            .roughness = mip < rough_mips ? static_cast<f32>(mip) /
                                                                static_cast<f32>(rough_mips - 1)
                                                          : -1.0F};
                        pipeline.push(pass.cmd, &constants, sizeof(constants));
                        vkCmdDraw(pass.cmd, 3, 1, 0, 0);
                        vkCmdEndRendering(pass.cmd);
                    }
                }
            });
        blurred_with_ = blur;
    }
    return maps;
}

void SkyPass::record_background(VkCommandBuffer cmd, VkExtent2D extent,
                                const FrameView& view) const {
    const rhi::GraphicsPipeline& pipeline = background_.pipeline();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    pipeline.bind_set(cmd, 0, set_);
    const BackgroundConstants constants = make_background_constants(
        view, vec2(static_cast<f32>(extent.width), static_cast<f32>(extent.height)));
    pipeline.push(cmd, &constants, sizeof(constants));
    vkCmdDraw(cmd, 3, 1, 0, 0); // one triangle covering the screen
}

void SkyPass::record_stars(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view) const {
    if (star_count_ == 0 || view.sky.star_brightness <= 0.0F) {
        return;
    }
    const rhi::GraphicsPipeline& pipeline = stars_.pipeline();
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    const vec2 resolution(static_cast<f32>(extent.width), static_cast<f32>(extent.height));
    const Camera camera = sky_camera(view);
    const StarConstants constants{
        .clip_from_world = camera.projection(resolution.x / resolution.y) * camera.view_rotation(),
        .stars = star_buffer_.device_address(),
        .resolution = resolution,
        .brightness = view.sky.star_brightness,
        .size = view.sky.star_size};
    pipeline.push(cmd, &constants, sizeof(constants));
    vkCmdDraw(cmd, star_count_ * 6, 1, 0, 0);
}

} // namespace plato::render
