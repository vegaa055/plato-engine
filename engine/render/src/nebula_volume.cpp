#include "nebula_volume.hpp"

#include <plato/core/log.hpp>
#include <plato/rhi/deletion_queue.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <cstring>
#include <span>
#include <utility>

namespace plato::render {

namespace {

constexpr VkFormat volume_format = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr u32 group_size = 4; ///< numthreads in nebula_bake.slang
constexpr u64 kept_frames = 600;

struct BakeConstants {
    VkDeviceAddress nebula = 0;
};

Result<rhi::Image> make_volume(const rhi::Device& device, std::string_view name) {
    constexpr u32 size = NebulaVolumes::texels;
    return rhi::Image::create(device,
                              {.name = name,
                               .extent = {.width = size, .height = size},
                               .format = volume_format,
                               .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                               .depth = size});
}

} // namespace

GpuNebula make_nebula(const NebulaDef& def, u32 texels) noexcept {
    const usize stars = std::min(def.stars.size(), NebulaDef::max_stars);
    GpuNebula gpu{.shape = vec4(1.0F / def.feature, def.raggedness, def.hollow, def.thickness),
                  .dust = vec4(def.dust_color, static_cast<f32>(stars)),
                  .gas = vec4(def.gas_color, def.glow),
                  .hot = vec4(def.hot_color, 0.0F),
                  // Somewhere else in the noise for each seed, never far: floats are fine near 0.
                  .offset =
                      vec4(static_cast<f32>(def.seed * 37U % 251U),
                           static_cast<f32>(def.seed * 101U % 241U),
                           static_cast<f32>(def.seed * 59U % 239U), static_cast<f32>(texels))};
    for (usize i = 0; i < stars; ++i) {
        gpu.star[i] = vec4(def.stars[i].position, def.stars[i].brightness);
        gpu.star_color[i] = vec4(def.stars[i].color, 0.0F);
    }
    return gpu;
}

Result<NebulaVolumes> NebulaVolumes::create(const rhi::Device& device, ShaderLibrary& shaders) {
    auto matter = ComputeShader::create(device, shaders,
                                        {.shader = "nebula_bake",
                                         .entry = "cs_matter",
                                         .name = "Nebula matter",
                                         .push_constant_size = sizeof(BakeConstants)});
    if (!matter) {
        return std::unexpected(std::move(matter.error()));
    }
    auto light = ComputeShader::create(device, shaders,
                                       {.shader = "nebula_bake",
                                        .entry = "cs_light",
                                        .name = "Nebula light",
                                        .push_constant_size = sizeof(BakeConstants)});
    if (!light) {
        return std::unexpected(std::move(light.error()));
    }
    auto sampler = rhi::Sampler::create(device, {.name = "Nebula"});
    if (!sampler) {
        return std::unexpected(std::move(sampler.error()));
    }
    return NebulaVolumes(device, std::move(*matter), std::move(*light), std::move(*sampler));
}

Result<NebulaVolumes::Kept*> NebulaVolumes::keep(const NebulaDef& def) {
    for (Kept& kept : kept_) {
        if (kept.def == def) {
            return &kept;
        }
    }
    Kept made;
    made.def = def;
    auto constants =
        rhi::Buffer::create(*device_, {.name = "Nebula",
                                       .size = sizeof(GpuNebula),
                                       .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                       .memory = rhi::MemoryUsage::Upload});
    if (!constants) {
        return std::unexpected(std::move(constants.error()));
    }
    made.constants = std::move(*constants);
    const GpuNebula gpu = make_nebula(def, texels);
    std::memcpy(made.constants.mapped().data(), &gpu, sizeof(gpu));
    auto volume = make_volume(*device_, "Nebula volume");
    if (!volume) {
        return std::unexpected(std::move(volume.error()));
    }
    made.volume = std::move(*volume);
    kept_.push_back(std::move(made));
    return &kept_.back();
}

void NebulaVolumes::add_bake(RenderGraph& graph, Kept& kept, GraphImage volume) {
    constexpr u32 groups = texels / group_size;
    const GraphImage matter = graph.import_image("Nebula matter", kept.matter, kept.matter_state);
    graph.add_pass("Nebula matter")
        .uses(matter, Use::ComputeImage, Before::Discard)
        .record([this, &kept](const PassContext& pass) {
            const rhi::ComputePipeline& pipeline = matter_.pipeline();
            const auto set = pass.sets->allocate(pipeline.set_layouts()[0], "Nebula matter");
            if (!set) {
                PLATO_LOG_ERROR("Nebula not made: {}", set.error());
                return;
            }
            rhi::write_storage_image(*device_, *set, 0, 0, kept.matter.view());
            pipeline.bind_set(pass.cmd, 0, *set);
            const BakeConstants constants{.nebula = kept.constants.device_address()};
            pipeline.dispatch(pass.cmd, &constants, sizeof(constants), groups, groups, groups);
        });
    graph.add_pass("Nebula light")
        .uses(matter, Use::ComputeSampled)
        .uses(volume, Use::ComputeImage, Before::Discard)
        .record([this, &kept](const PassContext& pass) {
            const rhi::ComputePipeline& pipeline = light_.pipeline();
            const auto set = pass.sets->allocate(pipeline.set_layouts()[0], "Nebula light");
            if (!set) {
                PLATO_LOG_ERROR("Nebula not made: {}", set.error());
                return;
            }
            rhi::write_storage_image(*device_, *set, 1, 0, kept.volume.view());
            rhi::write_image(*device_, *set, 2, kept.matter.view(), sampler_.handle(),
                             access_of(Use::ComputeSampled, VK_IMAGE_ASPECT_COLOR_BIT).layout);
            pipeline.bind_set(pass.cmd, 0, *set);
            const BakeConstants constants{.nebula = kept.constants.device_address()};
            pipeline.dispatch(pass.cmd, &constants, sizeof(constants), groups, groups, groups);
        });
}

void NebulaVolumes::begin_frame(rhi::DeletionQueue& deletions, u64 in_use_until) {
    ++frame_;
    // What a bake no longer needs, and what nobody has drawn for long.
    for (auto kept = kept_.begin(); kept != kept_.end();) {
        if (kept->made_with != VK_NULL_HANDLE && kept->matter) {
            deletions.push(in_use_until,
                           [old = std::exchange(kept->matter, {})]() mutable { old = {}; });
        }
        if (kept->last_used + kept_frames < frame_) {
            deletions.push(in_use_until, [volume = std::move(kept->volume),
                                          constants = std::move(kept->constants)]() mutable {
                volume = {};
                constants = {};
            });
            kept = kept_.erase(kept);
        } else {
            ++kept;
        }
    }
}

std::vector<NebulaVolumes::Drawn>
NebulaVolumes::add_to(RenderGraph& graph, std::span<const NebulaView> views, const dvec3& eye) {
    // The largest on the screen, the furthest first.
    std::vector<const NebulaView*> chosen;
    for (const NebulaView& view : views) {
        if (view.def != nullptr && view.radius > 0.0) {
            chosen.push_back(&view);
        }
    }
    const auto away = [&](const NebulaView* view) { return glm::length(view->position - eye); };
    std::ranges::stable_sort(chosen, {},
                             [&](const NebulaView* view) { return away(view) / view->radius; });
    chosen.resize(std::min(chosen.size(), max_nebulae));
    std::ranges::stable_sort(chosen, std::greater{}, away);

    std::vector<Drawn> drawn;
    for (const NebulaView* view : chosen) {
        auto found = keep(*view->def);
        if (!found) {
            PLATO_LOG_ERROR("Nebula not drawn: {}", found.error());
            continue;
        }
        Kept& kept = **found;
        // Two views may be of one definition.
        const auto same = std::ranges::find_if(
            drawn, [&](const Drawn& other) { return *other.view->def == kept.def; });
        if (same != drawn.end()) {
            drawn.push_back({.view = view, .volume = same->volume});
            continue;
        }
        kept.last_used = frame_;
        const GraphImage volume =
            graph.import_image("Nebula volume", kept.volume, kept.volume_state);
        if (kept.made_with != light_.pipeline().handle()) {
            auto matter = make_volume(*device_, "Nebula matter");
            if (!matter) {
                PLATO_LOG_ERROR("Nebula not drawn: {}", matter.error());
                continue;
            }
            kept.matter = std::move(*matter);
            kept.matter_state = {};
            add_bake(graph, kept, volume);
            kept.made_with = light_.pipeline().handle();
            ++made_;
        }
        drawn.push_back({.view = view, .volume = volume});
    }
    return drawn;
}

} // namespace plato::render
