// SpaceData: a FrameView's SpaceView as the shaders read it (lib/space.slang), with the tables
// of its atmospheres and rings, which are worked out and uploaded when one is first seen and
// kept while it is used. Internal to plato::render.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/render/renderer.hpp>
#include <plato/render/space.hpp>
#include <plato/rhi/buffer.hpp>

#include <array>
#include <list>
#include <vector>

#include "particle_pass.hpp"

namespace plato::rhi {
class DeletionQueue;
class StagingUploader;
} // namespace plato::rhi

namespace plato::render {

/// Mirrors GpuAtmosphere in lib/space.slang; and so on down.
struct GpuAtmosphere {
    vec4 centre{0.0F};
    vec4 rayleigh{0.0F};
    vec4 mie{0.0F};
    vec4 mie_swallowed{0.0F};
    vec4 layer{0.0F};
    vec4 refracted{0.0F};
    f32 top = 0.0F;
    f32 half_chord = 0.0F;
    u32 rings = 0;
    u32 shaded = 0;
    VkDeviceAddress through = 0;
    VkDeviceAddress multiple = 0;
    VkDeviceAddress gathered = 0;
    u32 smooth = 0;
    u32 reserved = 0;
};
static_assert(sizeof(GpuAtmosphere) == 144);

struct GpuRings {
    vec4 centre{0.0F};
    vec4 axis{0.0F};
    VkDeviceAddress profile = 0;
    uvec2 reserved{0};
};
static_assert(sizeof(GpuRings) == 48);

struct GpuSpace {
    vec4 sun{0.0F};
    vec4 direction{0.0F, 1.0F, 0.0F, 0.0F};
    u32 balls = 0;
    u32 atmospheres = 0;
    u32 rings = 0;
    u32 reserved = 0;
    std::array<vec4, max_space_balls> ball{};
    std::array<GpuAtmosphere, max_atmospheres> atmosphere{};
    std::array<GpuRings, max_rings> ring{};
};
static_assert(sizeof(GpuSpace) == 1072);

/// Mirrors GpuPlume in plume.slang.
struct GpuPlume {
    vec4 mouth{0.0F};
    vec4 along{0.0F};
    vec4 core{0.0F};
    vec4 edge{0.0F};
    vec4 state{0.0F};
};
static_assert(sizeof(GpuPlume) == 80);
[[nodiscard]] GpuPlume make_plume(const PlumeView& plume, const dvec3& camera) noexcept;

/// A planet's air and rings, or either: what is drawn of it at once.
struct AirDraw {
    u32 atmosphere = 0; ///< 1 + its number in GpuSpace; 0: none
    u32 rings = 0;
    dvec3 centre{0.0};
    f64 reach = 0.0; ///< of all of it, m
};

/// Which of a view's things are drawn, and what of a GpuSpace does not need the GPU. Pure.
struct SpaceChoice {
    GpuSpace gpu;
    std::vector<const AtmosphereView*> atmospheres; ///< in the order of GpuSpace's
    std::vector<const RingsView*> rings;
    std::vector<AirDraw> draws; ///< the furthest first
};
[[nodiscard]] SpaceChoice choose_space(const FrameView& view);

class SpaceData {
public:
    explicit SpaceData(const rhi::Device& device) noexcept
        : device_(&device) {}

    /// Before the frame's uploads are recorded. Writes what the view needs into
    /// `frame_buffer`, which the GPU must be done with. On failure there is nothing in space.
    [[nodiscard]] Result<> prepare(const FrameView& view, VkExtent2D extent,
                                   rhi::StagingUploader& uploader, rhi::DeletionQueue& deletions,
                                   u64 in_use_until, rhi::Buffer& frame_buffer);

    /// A GpuSpace; 0 if nothing in it changes how things are lit.
    [[nodiscard]] VkDeviceAddress space() const noexcept { return space_; }
    [[nodiscard]] std::span<const AirDraw> air() const noexcept { return choice_.draws; }
    [[nodiscard]] VkDeviceAddress plumes() const noexcept { return plumes_; } ///< GpuPlume[]
    [[nodiscard]] u32 plume_count() const noexcept { return plume_count_; }
    /// GpuParticleCloud, one for each of the view's.
    [[nodiscard]] VkDeviceAddress particles() const noexcept { return particles_; }
    /// Whether the planet around `centre` shades what is behind it by itself.
    [[nodiscard]] bool shades(const dvec3& centre, const FrameView& view) const noexcept;

    void clear() noexcept;

private:
    /// The tables of one atmosphere (around a planet of one size) or one set of rings.
    template <typename Def>
    struct Kept {
        Def def;
        f64 radius = 0.0;
        rhi::Buffer buffer;
        u64 last_used = 0;
    };
    [[nodiscard]] Result<VkDeviceAddress> atmosphere_tables(const AtmosphereView& view,
                                                            rhi::StagingUploader& uploader);
    [[nodiscard]] Result<VkDeviceAddress> ring_table(const RingsDef& def,
                                                     rhi::StagingUploader& uploader);

    const rhi::Device* device_;
    std::list<Kept<AtmosphereDef>> atmospheres_;
    std::list<Kept<RingsDef>> rings_;
    u64 frame_ = 0;
    SpaceChoice choice_;
    VkDeviceAddress space_ = 0;
    VkDeviceAddress plumes_ = 0;
    u32 plume_count_ = 0;
    VkDeviceAddress particles_ = 0;
};

} // namespace plato::render
