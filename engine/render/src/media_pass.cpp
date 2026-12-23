#include "media_pass.hpp"

#include <plato/core/log.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <cmath>
#include <span>
#include <utility>

namespace plato::render {

namespace {

/// Where a ball's edges are along one of the picture's axes, -1 to 1 across it: `aside` and
/// `ahead` its middle in the plane of that axis and the camera's forward, `slope` that of the
/// picture's edge. None if it is all to one side or behind.
std::optional<dvec2> across(f64 aside, f64 ahead, f64 radius, f64 slope) noexcept {
    const f64 away = std::hypot(aside, ahead);
    if (away <= radius) {
        return dvec2(-1.0, 1.0);
    }
    const f64 middle = std::atan2(aside, ahead);
    const f64 half = std::asin(radius / away);
    constexpr f64 side = 0.5 * pi - 1e-6;
    const f64 low = middle - half;
    const f64 high = middle + half;
    if (high <= -side || low >= side) {
        return std::nullopt;
    }
    const f64 from = low <= -side ? -1.0 : std::max(std::tan(low) / slope, -1.0);
    const f64 to = high >= side ? 1.0 : std::min(std::tan(high) / slope, 1.0);
    if (!(to > from)) {
        return std::nullopt;
    }
    return dvec2(from, to);
}

} // namespace

GpuEye make_eye(const Camera& camera, VkExtent2D extent) noexcept {
    const vec2 size(static_cast<f32>(extent.width), static_cast<f32>(extent.height));
    const auto slope = static_cast<f32>(std::tan(camera.vertical_fov * 0.5));
    return {.right = vec4(vec3(camera.right()) * (slope * size.x / size.y), size.x),
            .up = vec4(vec3(camera.up()) * slope, size.y),
            .forward = vec4(vec3(camera.forward()), static_cast<f32>(camera.near))};
}

NebulaConstants make_nebula_constants(const NebulaView& nebula, const Camera& camera,
                                      VkExtent2D extent) noexcept {
    const dquat turn = glm::conjugate(nebula.orientation);
    Camera inside = camera;
    inside.orientation = turn * camera.orientation;
    return {.eye = make_eye(inside, extent),
            .position = vec4(vec3(turn * (camera.position - nebula.position) / nebula.radius),
                             static_cast<f32>(nebula.radius))};
}

std::optional<VkRect2D> covered_by(const dvec3& centre, f64 radius, const Camera& camera,
                                   VkExtent2D extent) noexcept {
    const dvec3 to = centre - camera.position;
    const f64 ahead = glm::dot(to, camera.forward());
    const f64 slope = std::tan(camera.vertical_fov * 0.5);
    const auto width = static_cast<f64>(extent.width);
    const auto height = static_cast<f64>(extent.height);
    const auto x = across(glm::dot(to, camera.right()), ahead, radius, slope * width / height);
    const auto y = across(-glm::dot(to, camera.up()), ahead, radius, slope);
    if (!x || !y) {
        return std::nullopt;
    }
    // Whole pixels, and one more for the rounding.
    const auto first = [](f64 at, f64 size) {
        return static_cast<i32>(std::max(std::floor((at * 0.5 + 0.5) * size) - 1.0, 0.0));
    };
    const auto last = [](f64 at, f64 size) {
        return static_cast<i32>(std::min(std::ceil((at * 0.5 + 0.5) * size) + 1.0, size));
    };
    const VkOffset2D from{.x = first(x->x, width), .y = first(y->x, height)};
    return VkRect2D{.offset = from,
                    .extent = {.width = static_cast<u32>(last(x->y, width) - from.x),
                               .height = static_cast<u32>(last(y->y, height) - from.y)}};
}

Result<MediaPass> MediaPass::create(const rhi::Device& device, ShaderLibrary& shaders,
                                    VkFormat color) {
    auto air = ShaderPipeline::create(device, shaders,
                                      {.shader = "air",
                                       .name = "Air and rings",
                                       .push_constant_size = sizeof(AirConstants),
                                       .blend = rhi::BlendMode::Filter},
                                      color, VK_FORMAT_UNDEFINED);
    if (!air) {
        return std::unexpected(std::move(air.error()));
    }
    auto nebula = ShaderPipeline::create(device, shaders,
                                         {.shader = "nebula",
                                          .name = "Nebula",
                                          .push_constant_size = sizeof(NebulaConstants),
                                          .blend = rhi::BlendMode::Filter},
                                         color, VK_FORMAT_UNDEFINED);
    if (!nebula) {
        return std::unexpected(std::move(nebula.error()));
    }
    // The far sides of the boxes: they are there when the camera is in one, too.
    auto plume = ShaderPipeline::create(device, shaders,
                                        {.shader = "plume",
                                         .name = "Plumes",
                                         .push_constant_size = sizeof(PlumeConstants),
                                         .cull_mode = VK_CULL_MODE_FRONT_BIT,
                                         .blend = rhi::BlendMode::Additive},
                                        color, VK_FORMAT_UNDEFINED);
    if (!plume) {
        return std::unexpected(std::move(plume.error()));
    }
    auto nebulae = NebulaVolumes::create(device, shaders);
    if (!nebulae) {
        return std::unexpected(std::move(nebulae.error()));
    }
    auto sampler = rhi::Sampler::create(device, {.name = "Media"});
    if (!sampler) {
        return std::unexpected(std::move(sampler.error()));
    }
    return MediaPass(device, std::move(*air), std::move(*nebula), std::move(*plume),
                     std::move(*nebulae), std::move(*sampler));
}

bool MediaPass::bind(const PassContext& pass, const rhi::GraphicsPipeline& pipeline,
                     GraphImage depth, std::optional<GraphImage> volume) const {
    const auto set = pass.sets->allocate(pipeline.set_layouts()[0], "Media");
    if (!set) {
        PLATO_LOG_ERROR("Air, nebulae or plumes not drawn: {}", set.error());
        return false;
    }
    rhi::write_image(*device_, *set, 0, pass.graph->view(depth), sampler_.handle(),
                     access_of(Use::FragmentSampled, VK_IMAGE_ASPECT_DEPTH_BIT).layout);
    if (volume) {
        rhi::write_image(*device_, *set, 1, pass.graph->view(*volume), sampler_.handle(),
                         access_of(Use::FragmentSampled, VK_IMAGE_ASPECT_COLOR_BIT).layout);
    }
    vkCmdBindPipeline(pass.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.handle());
    pipeline.bind_set(pass.cmd, 0, *set);
    return true;
}

bool MediaPass::add_to(RenderGraph& graph, GraphImage light, GraphImage depth,
                       const FrameView& view, VkExtent2D extent, const SpaceData& space) {
    std::vector<NebulaVolumes::Drawn> nebulae =
        nebulae_.add_to(graph, view.space.nebulae, view.camera.position);
    if (nebulae.empty() && space.air().empty() && space.plume_count() == 0) {
        return false;
    }
    RenderPass& media = graph.add_pass("Media").color(light).uses(depth, Use::FragmentSampled);
    media.untimed(); // its parts are
    for (usize i = 0; i < nebulae.size(); ++i) {
        const bool again = std::ranges::any_of(std::span(nebulae).first(i), [&](const auto& other) {
            return other.volume.index == nebulae[i].volume.index;
        });
        if (!again) {
            media.uses(nebulae[i].volume, Use::FragmentSampled);
        }
    }
    media.record([this, depth, extent, &view, &space,
                  nebulae = std::move(nebulae)](const PassContext& pass) {
        // Both lists are the furthest first.
        usize next_air = 0;
        usize next_nebula = 0;
        const auto away = [&](const dvec3& centre) {
            return glm::length(centre - view.camera.position);
        };
        if (!space.air().empty() || !nebulae.empty()) {
            const rhi::GpuScope scope = pass.part("Air, rings, nebulae");
            while (next_air < space.air().size() || next_nebula < nebulae.size()) {
                const bool nebula =
                    next_nebula < nebulae.size() &&
                    (next_air == space.air().size() || away(nebulae[next_nebula].view->position) >=
                                                           away(space.air()[next_air].centre));
                const dvec3 centre =
                    nebula ? nebulae[next_nebula].view->position : space.air()[next_air].centre;
                const f64 reach =
                    nebula ? nebulae[next_nebula].view->radius : space.air()[next_air].reach;
                const auto part = covered_by(centre, reach, view.camera, extent);
                if (part) {
                    vkCmdSetScissor(pass.cmd, 0, 1, &*part);
                }
                if (nebula) {
                    const NebulaVolumes::Drawn& drawn = nebulae[next_nebula++];
                    const rhi::GraphicsPipeline& pipeline = nebula_.pipeline();
                    if (part && bind(pass, pipeline, depth, drawn.volume)) {
                        const NebulaConstants constants =
                            make_nebula_constants(*drawn.view, view.camera, extent);
                        pipeline.push(pass.cmd, &constants, sizeof(constants));
                        vkCmdDraw(pass.cmd, 3, 1, 0, 0);
                    }
                } else {
                    const AirDraw& drawn = space.air()[next_air++];
                    const rhi::GraphicsPipeline& pipeline = air_.pipeline();
                    if (part && bind(pass, pipeline, depth, std::nullopt)) {
                        const AirConstants constants{.eye = make_eye(view.camera, extent),
                                                     .sun_color =
                                                         vec4(view.lighting.sun_color, 0.0F),
                                                     .space = space.space(),
                                                     .atmosphere = drawn.atmosphere,
                                                     .rings = drawn.rings};
                        pipeline.push(pass.cmd, &constants, sizeof(constants));
                        vkCmdDraw(pass.cmd, 3, 1, 0, 0);
                    }
                }
            }
            const VkRect2D all{.offset = {0, 0}, .extent = extent};
            vkCmdSetScissor(pass.cmd, 0, 1, &all);
        }
        if (space.plume_count() > 0) {
            const rhi::GpuScope scope = pass.part("Plumes");
            const rhi::GraphicsPipeline& pipeline = plume_.pipeline();
            if (bind(pass, pipeline, depth, std::nullopt)) {
                const vec2 size(static_cast<f32>(extent.width), static_cast<f32>(extent.height));
                const PlumeConstants constants{.clip_from_world =
                                                   view.camera.projection(size.x / size.y) *
                                                   view.camera.view_rotation(),
                                               .plumes = space.plumes(),
                                               .nearest = static_cast<f32>(view.camera.near)};
                pipeline.push(pass.cmd, &constants, sizeof(constants));
                vkCmdDraw(pass.cmd, 36, space.plume_count(), 0, 0);
            }
        }
    });
    return true;
}

} // namespace plato::render
