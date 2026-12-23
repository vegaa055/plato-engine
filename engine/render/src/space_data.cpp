#include "space_data.hpp"

#include <plato/core/log.hpp>
#include <plato/core/profile.hpp>
#include <plato/core/time.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/upload.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <span>
#include <utility>

namespace plato::render {

namespace {

/// Tables nobody has used for this many frames go.
constexpr u64 kept_frames = 600;

/// The `most` of `views` that look largest from `eye`, by a radius `reach` gives; the ones
/// with none left out.
template <typename View, typename Reach>
std::vector<const View*> largest(std::span<const View> views, const dvec3& eye, usize most,
                                 Reach reach) {
    std::vector<std::pair<f64, const View*>> found;
    for (const View& view : views) {
        const f64 radius = std::invoke(reach, view);
        if (radius > 0.0) {
            found.emplace_back(radius / std::max(glm::length(view.position - eye), radius), &view);
        }
    }
    std::ranges::stable_sort(found, std::greater{}, [](const auto& entry) { return entry.first; });
    std::vector<const View*> chosen;
    for (usize i = 0; i < std::min(found.size(), most); ++i) {
        chosen.push_back(found[i].second);
    }
    return chosen;
}

/// Two things around the same planet: no two planets are this close.
bool together(const dvec3& a, const dvec3& b, f64 radius) noexcept {
    return glm::length(a - b) < 0.5 * radius;
}

f64 outer(const RingsView& rings) noexcept {
    return rings.def != nullptr && !rings.def->bands.empty() ? rings.def->bands.back().radius : 0.0;
}

Result<rhi::Buffer> make_table(const rhi::Device& device, std::string_view name,
                               std::span<const std::byte> bytes, rhi::StagingUploader& uploader) {
    auto buffer = rhi::Buffer::create(device, {.name = name,
                                               .size = bytes.size(),
                                               .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                                        VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                               .memory = rhi::MemoryUsage::GpuOnly});
    if (!buffer) {
        return buffer;
    }
    if (auto uploaded = uploader.upload(*buffer, bytes); !uploaded) {
        return std::unexpected(std::move(uploaded.error()));
    }
    return buffer;
}

} // namespace

GpuPlume make_plume(const PlumeView& plume, const dvec3& camera) noexcept {
    const PlumeDef& def = plume.def;
    const f32 throttle = std::clamp(plume.throttle, 0.0F, 1.0F);
    // The air outside holds it together: at a hundredth of the ground's pressure already half
    // as wide as in a vacuum.
    const f32 pressure = std::clamp(plume.pressure, 0.0F, 1.0F);
    const f32 held = pressure / (pressure + 0.01F);
    const f32 length = def.length * std::sqrt(throttle);
    return {.mouth = vec4(to_camera_relative(plume.position, camera), def.nozzle),
            .along = vec4(vec3(glm::normalize(plume.direction)), std::max(length, 1e-3F)),
            .core = vec4(def.core_color, def.brightness * std::sqrt(throttle)),
            .edge = vec4(def.edge_color, glm::mix(def.spread, 0.02F, held)),
            .state =
                vec4(def.knots * std::sqrt(pressure), def.nozzle * 3.2F, def.flicker, plume.phase)};
}

SpaceChoice choose_space(const FrameView& view) {
    SpaceChoice choice;
    const SpaceView& space = view.space;
    const dvec3 eye = view.camera.position;
    GpuSpace& gpu = choice.gpu;

    const f32 length = glm::length(view.lighting.sun_direction);
    const vec3 direction = length > 0.0F ? view.lighting.sun_direction / length : vec3(0, 1, 0);
    gpu.direction =
        vec4(direction, glm::radians(std::clamp(view.sky.sun_diameter, 0.05F, 90.0F)) * 0.5F);
    const bool somewhere = space.sun.radius > 0.0;
    if (somewhere) {
        gpu.sun =
            vec4(to_camera_relative(space.sun.position, eye), static_cast<f32>(space.sun.radius));
    }

    choice.atmospheres =
        largest(space.atmospheres, eye, max_atmospheres, [](const AtmosphereView& air) {
            return air.def != nullptr && air.radius > 0.0
                       ? air.radius + static_cast<f64>(air.def->height)
                       : 0.0;
        });
    choice.rings = largest(space.rings, eye, max_rings, outer);
    // A planet with air has its shadow with that.
    std::vector<const SpaceBall*> balls;
    for (const SpaceBall* ball :
         largest(space.balls, eye, space.balls.size(), &SpaceBall::radius)) {
        const bool has_air =
            std::ranges::any_of(choice.atmospheres, [&](const AtmosphereView* air) {
                return together(air->position, ball->position, air->radius);
            });
        if (!has_air && balls.size() < max_space_balls) {
            balls.push_back(ball);
        }
    }
    gpu.balls = static_cast<u32>(balls.size());
    for (usize i = 0; i < balls.size(); ++i) {
        gpu.ball[i] =
            vec4(to_camera_relative(balls[i]->position, eye), static_cast<f32>(balls[i]->radius));
    }

    gpu.rings = static_cast<u32>(choice.rings.size());
    for (usize i = 0; i < choice.rings.size(); ++i) {
        const RingsView& rings = *choice.rings[i];
        gpu.ring[i] = {.centre = vec4(to_camera_relative(rings.position, eye),
                                      static_cast<f32>(rings.def->bands.front().radius)),
                       .axis =
                           vec4(vec3(glm::normalize(rings.axis)), static_cast<f32>(outer(rings)))};
    }

    gpu.atmospheres = static_cast<u32>(choice.atmospheres.size());
    std::vector<bool> ring_drawn(choice.rings.size(), false);
    for (usize i = 0; i < choice.atmospheres.size(); ++i) {
        const AtmosphereView& air = *choice.atmospheres[i];
        const AtmosphereDef& def = *air.def;
        const f64 top = air.radius + static_cast<f64>(def.height);
        GpuAtmosphere& out = gpu.atmosphere[i];
        out = {.centre = vec4(to_camera_relative(air.position, eye), static_cast<f32>(air.radius)),
               .rayleigh = vec4(def.rayleigh, 1.0F / def.rayleigh_height),
               .mie = vec4(def.mie, 1.0F / def.mie_height),
               .mie_swallowed = vec4(def.mie_absorption, def.mie_forward),
               .layer = vec4(def.absorption, def.absorption_altitude),
               .refracted = vec4(def.refracted, 1.0F / def.absorption_width),
               .top = static_cast<f32>(top),
               .half_chord = static_cast<f32>(std::sqrt(top * top - air.radius * air.radius)),
               .smooth = air.smooth ? 1U : 0U};
        AirDraw draw{.atmosphere = static_cast<u32>(i) + 1,
                     .rings = 0,
                     .centre = air.position,
                     .reach = top};
        for (usize r = 0; r < choice.rings.size(); ++r) {
            if (!ring_drawn[r] && together(choice.rings[r]->position, air.position, air.radius)) {
                ring_drawn[r] = true;
                out.rings = static_cast<u32>(r) + 1;
                draw.rings = out.rings;
                draw.reach = std::max(top, outer(*choice.rings[r]));
                break;
            }
        }
        // Which balls' shadows can touch it. (Its light is asked for at every step of every
        // ray through it: rarely is it any.)
        const dvec3 to_sun = somewhere ? glm::normalize(space.sun.position - air.position)
                                       : dvec3(glm::normalize(direction));
        const f64 angle = somewhere
                              ? space.sun.radius / glm::length(space.sun.position - air.position)
                              : static_cast<f64>(gpu.direction.w);
        for (usize b = 0; b < balls.size(); ++b) {
            const dvec3 to_ball = balls[b]->position - air.position;
            const f64 along = glm::dot(to_ball, to_sun);
            const f64 across = glm::length(to_ball - to_sun * along);
            if (along > 0.0 && across < top + balls[b]->radius + along * angle * 1.1) {
                out.shaded |= 1U << b;
            }
        }
        choice.draws.push_back(draw);
    }
    for (usize r = 0; r < choice.rings.size(); ++r) {
        if (!ring_drawn[r]) {
            choice.draws.push_back({.atmosphere = 0,
                                    .rings = static_cast<u32>(r) + 1,
                                    .centre = choice.rings[r]->position,
                                    .reach = outer(*choice.rings[r])});
        }
    }
    std::ranges::stable_sort(choice.draws, std::greater{},
                             [&](const AirDraw& draw) { return glm::length(draw.centre - eye); });
    return choice;
}

Result<VkDeviceAddress> SpaceData::atmosphere_tables(const AtmosphereView& view,
                                                     rhi::StagingUploader& uploader) {
    for (auto& kept : atmospheres_) {
        if (kept.radius == view.radius && kept.def == *view.def) {
            kept.last_used = frame_;
            return kept.buffer.device_address();
        }
    }
    const Stopwatch timer;
    const Air air(*view.def, view.radius);
    const AtmosphereTables& tables = air.tables();
    std::vector<vec4> all = tables.through;
    all.insert(all.end(), tables.multiple.begin(), tables.multiple.end());
    all.insert(all.end(), tables.gathered.begin(), tables.gathered.end());
    auto buffer =
        make_table(*device_, "Atmosphere", std::as_bytes(std::span<const vec4>(all)), uploader);
    if (!buffer) {
        return std::unexpected(std::move(buffer.error()));
    }
    PLATO_LOG_INFO("Atmosphere of a planet of radius {:.4g} m worked out in {:.1f} ms", view.radius,
                   timer.elapsed_seconds() * 1000.0);
    atmospheres_.push_back({.def = *view.def,
                            .radius = view.radius,
                            .buffer = std::move(*buffer),
                            .last_used = frame_});
    return atmospheres_.back().buffer.device_address();
}

Result<VkDeviceAddress> SpaceData::ring_table(const RingsDef& def, rhi::StagingUploader& uploader) {
    for (auto& kept : rings_) {
        if (kept.def == def) {
            kept.last_used = frame_;
            return kept.buffer.device_address();
        }
    }
    const RingProfile profile = make_ring_profile(def);
    auto buffer = make_table(*device_, "Rings",
                             std::as_bytes(std::span<const vec4>(profile.texels)), uploader);
    if (!buffer) {
        return std::unexpected(std::move(buffer.error()));
    }
    rings_.push_back(
        {.def = def, .radius = 0.0, .buffer = std::move(*buffer), .last_used = frame_});
    return rings_.back().buffer.device_address();
}

Result<> SpaceData::prepare(const FrameView& view, VkExtent2D extent,
                            rhi::StagingUploader& uploader, rhi::DeletionQueue& deletions,
                            u64 in_use_until, rhi::Buffer& frame_buffer) {
    PLATO_PROFILE_ZONE("SpaceData::prepare");
    ++frame_;
    space_ = 0;
    plumes_ = 0;
    plume_count_ = 0;
    particles_ = 0;
    choice_ = {};
    const auto drop_unused = [&](auto& kept) {
        for (auto entry = kept.begin(); entry != kept.end();) {
            if (entry->last_used + kept_frames < frame_) {
                deletions.push(in_use_until,
                               [old = std::move(entry->buffer)]() mutable { old = {}; });
                entry = kept.erase(entry);
            } else {
                ++entry;
            }
        }
    };
    drop_unused(atmospheres_);
    drop_unused(rings_);
    if (view.space.empty() && view.particles.empty()) {
        return {};
    }

    SpaceChoice choice = choose_space(view);
    for (usize i = 0; i < choice.atmospheres.size(); ++i) {
        const auto tables = atmosphere_tables(*choice.atmospheres[i], uploader);
        if (!tables) {
            return std::unexpected(tables.error());
        }
        constexpr u64 through =
            u64{AtmosphereTables::through_mus} * AtmosphereTables::through_heights * sizeof(vec4);
        constexpr u64 light =
            u64{AtmosphereTables::light_mus} * AtmosphereTables::light_heights * sizeof(vec4);
        choice.gpu.atmosphere[i].through = *tables;
        choice.gpu.atmosphere[i].multiple = *tables + through;
        choice.gpu.atmosphere[i].gathered = *tables + through + light;
    }
    for (usize i = 0; i < choice.rings.size(); ++i) {
        const auto table = ring_table(*choice.rings[i]->def, uploader);
        if (!table) {
            return std::unexpected(table.error());
        }
        choice.gpu.ring[i].profile = *table;
    }

    const usize plumes = std::min(view.space.plumes.size(), max_plumes);
    const u64 clouds_at = sizeof(GpuSpace);
    const u64 plumes_at = clouds_at + view.particles.size() * sizeof(GpuParticleCloud);
    const u64 size = plumes_at + plumes * sizeof(GpuPlume);
    if (frame_buffer.size() < size) {
        auto grown =
            rhi::Buffer::create(*device_, {.name = "Space frame data",
                                           .size = std::max<u64>(size + size / 2, 16 * 1024),
                                           .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                    VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = rhi::MemoryUsage::Dynamic});
        if (!grown) {
            return std::unexpected(std::move(grown.error()));
        }
        frame_buffer = std::move(*grown);
    }
    std::byte* bytes = frame_buffer.mapped().data();
    const VkDeviceAddress base = frame_buffer.device_address();
    std::memcpy(bytes, &choice.gpu, sizeof(choice.gpu));
    const vec2 resolution(static_cast<f32>(extent.width), static_cast<f32>(extent.height));
    for (usize i = 0; i < view.particles.size(); ++i) {
        const ParticleView& particles = view.particles[i];
        const GpuParticleCloud cloud =
            make_particle_cloud(particles, view.camera, resolution, particles.sunlit ? base : 0);
        std::memcpy(bytes + clouds_at + i * sizeof(cloud), &cloud, sizeof(cloud));
    }
    for (usize i = 0; i < plumes; ++i) {
        const PlumeView& plume = view.space.plumes[i];
        if (plume.throttle > 0.0F) {
            const GpuPlume gpu = make_plume(plume, view.camera.position);
            std::memcpy(bytes + plumes_at + plume_count_ * sizeof(gpu), &gpu, sizeof(gpu));
            ++plume_count_;
        }
    }
    const GpuSpace& gpu = choice.gpu;
    if (gpu.balls > 0 || gpu.atmospheres > 0 || gpu.rings > 0) {
        space_ = base;
    }
    plumes_ = base + plumes_at;
    particles_ = base + clouds_at;
    choice_ = std::move(choice);
    return {};
}

bool SpaceData::shades(const dvec3& centre, const FrameView& view) const noexcept {
    if (space_ == 0) {
        return false;
    }
    const auto around = [&](const auto& thing) {
        return together(thing.position, centre, thing.radius);
    };
    return std::ranges::any_of(view.space.balls, around) ||
           std::ranges::any_of(view.space.atmospheres, around);
}

void SpaceData::clear() noexcept {
    atmospheres_.clear();
    rings_.clear();
}

} // namespace plato::render
