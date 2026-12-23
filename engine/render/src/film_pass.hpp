// FilmPass: the scene's light made into the picture on the screen. Internal to plato::render.
//
//   Bloom   (bloom.slang) the light at half the size, and half that, ..., then each blended
//           into the next larger again: images of the graph's own, by the graph's passes.
//   Meter   one of the small ones copied back for ExposureControl (exposure.hpp).
//   Film    (film.slang) bloom, exposure, tone curve, fade and dither, onto the target.
//
// What is not asked for is not drawn: with no bloom and no automatic exposure only the last
// pass runs.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/render/environment.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/descriptors.hpp>

#include <optional>
#include <vector>

#include "render_graph.hpp"
#include "shader_pipeline.hpp"

namespace plato::render {

/// The scene's light: no upper end, and fine steps in the dark.
inline constexpr VkFormat light_format = VK_FORMAT_R16G16B16A16_SFLOAT;

/// Mirrors BloomConstants in bloom.slang.
struct BloomConstants {
    vec2 texel;
    vec2 size;
    f32 spread = 0.0F;
    u32 first = 0;
};
static_assert(sizeof(BloomConstants) == 24);

/// Mirrors FilmConstants in film.slang.
struct FilmConstants {
    vec2 resolution;
    f32 exposure = 1.0F;
    f32 bloom = 0.0F;
    f32 fade = 0.0F;
    u32 curve = 0;
};
static_assert(sizeof(FilmConstants) == 24);

/// The sizes bloom goes through for a picture of `extent`: halves, down to a few pixels.
[[nodiscard]] std::vector<VkExtent2D> bloom_sizes(VkExtent2D extent);

/// Light copied back from the GPU by one frame in flight.
struct Meter {
    rhi::Buffer pixels; ///< light_format
    VkExtent2D extent{};
    bool pending = false;
    AccessState state;
    std::vector<f32> luminances; ///< reused

    /// Once the GPU has finished the frame: metered_light() of it, once.
    [[nodiscard]] std::optional<f32> read();
};

class FilmPass {
public:
    [[nodiscard]] static Result<FilmPass> create(const rhi::Device& device, ShaderLibrary& shaders,
                                                 VkFormat target);

    struct Settings {
        Film film;
        f32 stops = 0.0F; ///< the exposure to use, whatever `film` says of it
        f32 fade = 0.0F;
    };
    /// The passes from `scene` (light_format, `extent`) to `target`. `meter`: filled if the
    /// exposure is automatic (the GPU must be done with it); must last until the graph has
    /// executed.
    void add_to(RenderGraph& graph, GraphImage scene, GraphImage target, VkExtent2D extent,
                const Settings& settings, Meter& meter);

    /// Drawn to the target's format.
    [[nodiscard]] ShaderPipeline& film() noexcept { return film_; }
    /// Fixed formats.
    [[nodiscard]] ShaderPipeline& down() noexcept { return down_; }
    [[nodiscard]] ShaderPipeline& up() noexcept { return up_; }

private:
    FilmPass(const rhi::Device& device, ShaderPipeline film, ShaderPipeline down, ShaderPipeline up,
             rhi::Sampler sampler) noexcept
        : device_(&device)
        , film_(std::move(film))
        , down_(std::move(down))
        , up_(std::move(up))
        , sampler_(std::move(sampler)) {}

    void add_meter(RenderGraph& graph, GraphImage light, VkExtent2D extent, Meter& meter) const;

    const rhi::Device* device_;
    ShaderPipeline film_;
    ShaderPipeline down_;
    ShaderPipeline up_;
    rhi::Sampler sampler_;
};

} // namespace plato::render
