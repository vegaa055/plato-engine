#include "film_pass.hpp"

#include <plato/core/log.hpp>
#include <plato/rhi/device.hpp>

#include <glm/gtc/packing.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "exposure.hpp"

namespace plato::render {

namespace {

/// Names for the graph's images: they are found again by them from frame to frame.
constexpr std::array<std::string_view, 8> bloom_names{"Bloom 1/2",   "Bloom 1/4",  "Bloom 1/8",
                                                      "Bloom 1/16",  "Bloom 1/32", "Bloom 1/64",
                                                      "Bloom 1/128", "Bloom 1/256"};

/// The picture that is metered is no taller than this.
constexpr u32 meter_height = 64;

vec2 size_of(VkExtent2D extent) noexcept {
    return {static_cast<f32>(extent.width), static_cast<f32>(extent.height)};
}

/// Draws the whole target from `images`.
template <typename Constants>
void draw_over(const PassContext& pass, const rhi::GraphicsPipeline& pipeline,
               std::span<const GraphImage> images, VkSampler sampler, const Constants& constants) {
    vkCmdBindPipeline(pass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    if (!pass.bind_images(pipeline, images, sampler)) {
        return;
    }
    pipeline.push(pass.cmd, &constants, sizeof(constants));
    vkCmdDraw(pass.cmd, 3, 1, 0, 0);
}

} // namespace

std::vector<VkExtent2D> bloom_sizes(VkExtent2D extent) {
    std::vector<VkExtent2D> sizes;
    while (sizes.size() < bloom_names.size()) {
        extent = {.width = std::max(extent.width / 2, 1U),
                  .height = std::max(extent.height / 2, 1U)};
        if (!sizes.empty() && std::min(extent.width, extent.height) < 4) {
            break;
        }
        sizes.push_back(extent);
    }
    return sizes;
}

std::optional<f32> Meter::read() {
    if (!pending) {
        return std::nullopt;
    }
    pending = false;
    const usize count = usize{extent.width} * extent.height;
    std::vector<u16> halves(count * 4);
    std::memcpy(halves.data(), pixels.mapped().data(), halves.size() * sizeof(u16));
    luminances.resize(count);
    for (usize i = 0; i < count; ++i) {
        luminances[i] =
            luminance({glm::unpackHalf1x16(halves[4 * i]), glm::unpackHalf1x16(halves[4 * i + 1]),
                       glm::unpackHalf1x16(halves[4 * i + 2])});
    }
    return metered_light(luminances);
}

Result<FilmPass> FilmPass::create(const rhi::Device& device, ShaderLibrary& shaders,
                                  VkFormat target) {
    auto film = ShaderPipeline::create(
        device, shaders,
        {.shader = "film", .name = "Film", .push_constant_size = sizeof(FilmConstants)}, target,
        VK_FORMAT_UNDEFINED);
    if (!film) {
        return std::unexpected(std::move(film.error()));
    }
    auto down = ShaderPipeline::create(device, shaders,
                                       {.shader = "bloom",
                                        .name = "Bloom down",
                                        .push_constant_size = sizeof(BloomConstants),
                                        .fragment_entry = "fs_down"},
                                       light_format, VK_FORMAT_UNDEFINED);
    if (!down) {
        return std::unexpected(std::move(down.error()));
    }
    auto up = ShaderPipeline::create(device, shaders,
                                     {.shader = "bloom",
                                      .name = "Bloom up",
                                      .push_constant_size = sizeof(BloomConstants),
                                      .blend = rhi::BlendMode::Alpha,
                                      .fragment_entry = "fs_up"},
                                     light_format, VK_FORMAT_UNDEFINED);
    if (!up) {
        return std::unexpected(std::move(up.error()));
    }
    auto sampler = rhi::Sampler::create(device, {.name = "Film"});
    if (!sampler) {
        return std::unexpected(std::move(sampler.error()));
    }
    return FilmPass(device, std::move(*film), std::move(*down), std::move(*up),
                    std::move(*sampler));
}

void FilmPass::add_to(RenderGraph& graph, GraphImage scene, GraphImage target, VkExtent2D extent,
                      const Settings& settings, Meter& meter) {
    const Bloom& bloom = settings.film.bloom;
    const bool metered = settings.film.exposure.automatic;
    std::optional<GraphImage> spread;
    if (bloom.strength > 0.0F || metered) {
        const std::vector<VkExtent2D> sizes = bloom_sizes(extent);
        std::vector<GraphImage> images;
        GraphImage from = scene;
        VkExtent2D from_size = extent;
        for (usize i = 0; i < sizes.size(); ++i) {
            const GraphImage to = graph.create_image(
                {.name = bloom_names[i], .extent = sizes[i], .format = light_format});
            graph.add_pass("Bloom")
                .covers(to)
                .uses(from, Use::FragmentSampled)
                .record([this, from,
                         constants =
                             BloomConstants{.texel = 1.0F / size_of(from_size),
                                            .size = size_of(sizes[i]),
                                            .spread = 0.0F,
                                            .first = i == 0 ? 1U : 0U}](const PassContext& pass) {
                    draw_over(pass, down_.pipeline(), std::span(&from, 1), sampler_.handle(),
                              constants);
                });
            images.push_back(to);
            from = to;
            from_size = sizes[i];
        }
        if (metered) {
            usize small = 0;
            while (small + 1 < sizes.size() && sizes[small].height > meter_height) {
                ++small;
            }
            add_meter(graph, images[small], sizes[small], meter);
        }
        if (bloom.strength > 0.0F) {
            for (usize i = sizes.size() - 1; i > 0; --i) {
                graph.add_pass("Bloom")
                    .color(images[i - 1])
                    .uses(images[i], Use::FragmentSampled)
                    .record([this, smaller = images[i],
                             constants = BloomConstants{.texel = 1.0F / size_of(sizes[i]),
                                                        .size = size_of(sizes[i - 1]),
                                                        .spread = bloom.spread,
                                                        .first = 0}](const PassContext& pass) {
                        draw_over(pass, up_.pipeline(), std::span(&smaller, 1), sampler_.handle(),
                                  constants);
                    });
            }
            spread = images.front();
        }
    }

    RenderPass& film = graph.add_pass("Film");
    film.covers(target).uses(scene, Use::FragmentSampled);
    if (spread) {
        film.uses(*spread, Use::FragmentSampled);
    }
    const auto curve = parse_tone(settings.film.tone).value_or(ToneCurve::Neutral);
    film.record(
        [this, images = std::array{scene, spread.value_or(scene)},
         constants = FilmConstants{.resolution = size_of(extent),
                                   .exposure = std::exp2(settings.stops),
                                   .bloom = spread ? bloom.strength : 0.0F,
                                   .fade = std::clamp(settings.fade, 0.0F, 1.0F),
                                   .curve = static_cast<u32>(curve)}](const PassContext& pass) {
            draw_over(pass, film_.pipeline(), images, sampler_.handle(), constants);
        });
}

void FilmPass::add_meter(RenderGraph& graph, GraphImage light, VkExtent2D extent,
                         Meter& meter) const {
    const u64 size = u64{extent.width} * extent.height * 8;
    if (meter.pixels.size() < size) {
        auto buffer = rhi::Buffer::create(*device_, {.name = "Light meter",
                                                     .size = size,
                                                     .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                     .memory = rhi::MemoryUsage::Readback});
        if (!buffer) {
            PLATO_LOG_ERROR("No light meter: {}", buffer.error());
            return;
        }
        meter.pixels = std::move(*buffer);
    }
    meter.extent = extent;
    meter.pending = true;
    meter.state = {}; // the GPU is done with it, and the CPU too
    const GraphBuffer pixels = graph.import_buffer("Light meter", meter.state);
    graph.add_pass("Light meter")
        .uses(light, Use::CopySource)
        .uses(pixels, Use::CopyTarget, Before::Discard)
        .record([&meter, light](const PassContext& pass) {
            const VkBufferImageCopy region{
                .bufferOffset = 0,
                .bufferRowLength = 0, // tightly packed
                .bufferImageHeight = 0,
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                     .mipLevel = 0,
                                     .baseArrayLayer = 0,
                                     .layerCount = 1},
                .imageOffset = {0, 0, 0},
                .imageExtent = {meter.extent.width, meter.extent.height, 1}};
            vkCmdCopyImageToBuffer(pass.cmd, pass.graph->image(light),
                                   VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, meter.pixels.handle(), 1,
                                   &region);
        });
    graph.finish(pixels, Use::HostRead);
}

} // namespace plato::render
