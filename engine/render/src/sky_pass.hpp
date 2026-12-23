// SkyPass: everything at infinity. Internal to plato::render.
//
//   - Bake (sky_bake.slang): the nebula and the milky way into a cube map, in a pass of
//     its own, whenever the bake settings or the bake shader change.
//   - Light (sky_light.slang): that cube map blurred, by roughness, for what the sky lights
//     and is reflected in; after each bake.
//   - Background (background.slang): one fullscreen triangle sampling the cube map, plus
//     the deep-space colour and the sun's disc. Drawn first, without depth.
//   - Stars (stars.slang): the starfield as point sprites, additive, at the far plane.
//     Generated and uploaded whenever the star settings change.
//
// None of it depends on where the camera is, only on where it looks.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/render/environment.hpp>
#include <plato/render/renderer.hpp>
#include <plato/render/starfield.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/descriptors.hpp>

#include <optional>

#include "lit_set.hpp"
#include "render_graph.hpp"
#include "shader_pipeline.hpp"

namespace plato::rhi {
class DeletionQueue;
class StagingUploader;
} // namespace plato::rhi

namespace plato::render {

/// Mirrors BackgroundConstants in background.slang; the pipeline checks the size
/// against the shader's reflected block, so a mismatch fails at load or reload time.
struct BackgroundConstants {
    vec4 base_color;     ///< rgb: deep-space colour (linear), a: the sun's disc's brightness
    vec4 camera_right;   ///< xyz: camera right * tan(fov/2) * aspect
    vec4 camera_up;      ///< xyz: camera up * tan(fov/2)
    vec4 camera_forward; ///< xyz: camera forward
    vec4 sun_direction;  ///< xyz: towards the sun, unit
    vec4 sun_color;      ///< rgb: the sun light's colour, a: glow strength
    vec2 resolution;     ///< pixels
    f32 pixel_angle;     ///< radians per pixel (vertically)
    f32 sun_radius;      ///< the disc's angular radius, radians (0: none)
};
static_assert(sizeof(BackgroundConstants) == 112);

/// Mirrors SkyBakeConstants in sky_bake.slang.
struct SkyBakeConstants {
    vec4 nebula; ///< rgb: colour, a: strength
    vec4 pole;   ///< xyz: galactic pole (unit), w: band width
    vec4 params; ///< x: nebula scale, y: milky way strength, z: face, w: face size
};
static_assert(sizeof(SkyBakeConstants) == 48);

/// Mirrors SkyLightConstants in sky_light.slang.
struct SkyLightConstants {
    f32 face = 0.0F;
    f32 size = 0.0F;
    f32 roughness = 0.0F; ///< below 0: matte
    f32 reserved = 0.0F;
};
static_assert(sizeof(SkyLightConstants) == 16);

/// Mirrors StarConstants in stars.slang.
struct StarConstants {
    mat4 clip_from_world;    ///< projection * view rotation
    VkDeviceAddress stars{}; ///< Star[]
    vec2 resolution;
    f32 brightness;
    f32 size;
};
static_assert(sizeof(StarConstants) == 88);

/// The constants for `view` on a `resolution`-pixel target. Only the camera's
/// orientation matters: the sky is infinitely far away.
[[nodiscard]] BackgroundConstants make_background_constants(const FrameView& view,
                                                            vec2 resolution) noexcept;

/// The bake's constants for `face` (0-5) of a `size`-texel cube map.
[[nodiscard]] SkyBakeConstants make_bake_constants(const Sky& sky, u32 face, u32 size) noexcept;

/// The direction through `st` (each in [-1, 1], t down the image) on cube face `face`
/// (+x, -x, +y, -y, +z, -z), as Vulkan samples cube maps; sky_bake.slang's twin.
[[nodiscard]] vec3 cube_direction(u32 face, vec2 st) noexcept;

/// The face `direction` samples, and where on it (st in [-1, 1]): Vulkan's rule.
[[nodiscard]] u32 cube_face(vec3 direction, vec2& st) noexcept;

class SkyPass {
public:
    static constexpr VkFormat cube_format = VK_FORMAT_R16G16B16A16_SFLOAT;
    /// The light's mips: reflections from smooth to rough, then the matte one. frame.slang
    /// counts on them.
    static constexpr u32 rough_mips = 5;
    static constexpr u32 light_mips = rough_mips + 1;
    static constexpr u32 light_size = 256;

    [[nodiscard]] static Result<SkyPass> create(const rhi::Device& device, ShaderLibrary& shaders,
                                                VkFormat color, VkFormat depth,
                                                u32 cube_size = 512);

    /// Before the frame's uploads are recorded: new stars if the view's, or the settings
    /// they are generated from, changed (the old buffer is retired after `in_use_until`).
    [[nodiscard]] Result<> update_stars(const FrameView& view, rhi::StagingUploader& uploader,
                                        rhi::DeletionQueue& deletions, u64 in_use_until);
    /// The cube maps, for the passes that draw the background and what is lit to use
    /// (FragmentSampled); with passes that make them first, if the sky or their shaders
    /// changed. `sky` must last until the graph has executed, which it must be.
    struct Maps {
        GraphImage sky;
        GraphImage light;
    };
    [[nodiscard]] Maps add_to(RenderGraph& graph, const Sky& sky);
    /// Inside rendering to an `extent`-sized target.
    void record_background(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view) const;
    void record_stars(VkCommandBuffer cmd, VkExtent2D extent, const FrameView& view) const;

    /// The pipelines drawn to the frame's target, and the bake's (fixed formats).
    [[nodiscard]] ShaderPipeline& background() noexcept { return background_; }
    [[nodiscard]] ShaderPipeline& stars() noexcept { return stars_; }
    [[nodiscard]] ShaderPipeline& bake_pipeline() noexcept { return bake_; }
    [[nodiscard]] ShaderPipeline& light_pipeline() noexcept { return blur_; }
    /// For LitSet.
    [[nodiscard]] SampledImage light() const noexcept {
        return {light_.view(), light_sampler_.handle()};
    }

    [[nodiscard]] u32 star_count() const noexcept { return star_count_; }
    [[nodiscard]] u32 bakes() const noexcept { return bakes_; }

private:
    SkyPass(const rhi::Device& device, ShaderPipeline background, ShaderPipeline stars,
            ShaderPipeline bake, ShaderPipeline blur) noexcept;

    const rhi::Device* device_;
    ShaderPipeline background_;
    ShaderPipeline stars_;
    ShaderPipeline bake_;
    ShaderPipeline blur_; ///< sky_light.slang
    rhi::Image cube_;
    AccessState cube_state_;
    rhi::Image light_;
    AccessState light_state_;
    rhi::Sampler sampler_;
    rhi::Sampler light_sampler_; ///< with mips
    rhi::DescriptorSetLayout set_layout_;
    rhi::DescriptorPool pool_;
    VkDescriptorSet set_ = VK_NULL_HANDLE;

    /// What the cube map holds (no value: nothing yet) and the pipeline that baked it.
    std::optional<SkyBakeConstants> baked_;
    VkPipeline baked_with_ = VK_NULL_HANDLE;
    VkPipeline blurred_with_ = VK_NULL_HANDLE;
    u32 bakes_ = 0;

    std::optional<StarFieldDesc> stars_made_; ///< generated from this
    u64 stars_given_ = 0;                     ///< or FrameView::stars_version
    rhi::Buffer star_buffer_;
    u32 star_count_ = 0;
};

} // namespace plato::render
