#include <plato/core/assert.hpp>
#include <plato/core/time.hpp>
#include <plato/particles/solver.hpp>
#include <plato/platform/os.hpp>
#include <plato/rhi/buffer.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/gpu_profiler.hpp>
#include <plato/rhi/pipeline.hpp>
#include <plato/rhi/shader.hpp>
#include <plato/rhi/timeline.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <optional>
#include <unordered_map>
#include <utility>

namespace plato::particles {

namespace {

constexpr u32 group_size = 256; ///< both shaders'
constexpr u32 slot_count = 3;   ///< submissions under way, at most
constexpr usize steps_per_submission = 64;
/// Pairs in a submission of more than one step: well under the seconds after which
/// Windows resets a GPU that does not answer.
constexpr f64 pairs_per_submission = 2e10;

/// Mirrors Pull in particle_pull.slang.
struct Pull {
    vec3 position{0.0F};
    f32 gm = 0.0F;
    f32 radius = 0.0F;
    std::array<u32, 3> reserved{};
};
static_assert(sizeof(Pull) == 32);

/// Mirrors StepData in particle_pull.slang.
struct StepData {
    vec3 origin_acceleration{0.0F};
    u32 pull_count = 0;
    std::array<Pull, sim::max_particle_pulls> pulls{};
};
static_assert(sizeof(StepData) == 16 + 32 * sim::max_particle_pulls);

/// Mirrors PullConstants in particle_pull.slang.
struct PullConstants {
    VkDeviceAddress places = 0;
    VkDeviceAddress motions = 0;
    VkDeviceAddress step = 0;
    u32 count = 0;
    u32 pulling = 0;
    f32 softening2 = 0.0F;
    f32 kick = 0.0F;
};
static_assert(sizeof(PullConstants) == 40);

/// Mirrors DriftConstants in particle_drift.slang.
struct DriftConstants {
    VkDeviceAddress places = 0;
    VkDeviceAddress motions = 0;
    u32 count = 0;
    u32 reserved = 0;
};
static_assert(sizeof(DriftConstants) == 24);

struct Cloud {
    rhi::Buffer places;
    rhi::Buffer motions;
    u32 count = 0;
    u32 pulling = 0;
    usize pulls = 0;  ///< bodies, in the latest step
    f64 length = 1.0; ///< m per unit
    f64 step = 1.0;   ///< s
    f32 softening2 = 0.0F;
};

/// One submission's commands and step data. Reused once the GPU passes `submitted`.
struct Slot {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    rhi::Buffer steps;
    u64 submitted = 0;
    usize recorded = 0; ///< steps in it
};

void barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 from, VkAccessFlags2 written,
             VkPipelineStageFlags2 to, VkAccessFlags2 then) {
    VkMemoryBarrier2 memory{};
    memory.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    memory.srcStageMask = from;
    memory.srcAccessMask = written;
    memory.dstStageMask = to;
    memory.dstAccessMask = then;
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &memory;
    vkCmdPipelineBarrier2(cmd, &dependency);
}

constexpr VkAccessFlags2 storage_access =
    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

/// Between two passes that read and write the particles.
void between_passes(VkCommandBuffer cmd) {
    barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, storage_access);
}

/// The step in the cloud's units.
StepData to_units(const sim::ParticleStep& step, const Cloud& cloud) {
    const f64 per_length = 1.0 / cloud.length;
    const f64 time2 = cloud.step * cloud.step;
    StepData data;
    data.origin_acceleration = vec3(step.origin_acceleration * time2 * per_length);
    data.pull_count = static_cast<u32>(std::min(step.pulls.size(), data.pulls.size()));
    for (u32 i = 0; i < data.pull_count; ++i) {
        const sim::ParticlePull& pull = step.pulls[i];
        data.pulls[i] = {
            .position = vec3(pull.position * per_length),
            .gm = static_cast<f32>(pull.gm * time2 * per_length * per_length * per_length),
            .radius = static_cast<f32>(pull.radius * per_length)};
    }
    return data;
}

} // namespace

struct ParticleSolver::Impl {
    const rhi::Device* device;
    rhi::ComputePipeline drift;
    rhi::ComputePipeline pull;
    std::optional<rhi::Timeline> timeline;
    rhi::GpuProfiler profiler;
    std::array<Slot, slot_count> slots;
    u32 next_slot = 0;
    std::unordered_map<CloudId, Cloud> clouds;
    CloudId next_id = 1;
    SolverStats stats;

    explicit Impl(const rhi::Device& on) noexcept
        : device(&on) {}
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    Impl(Impl&&) = delete;
    Impl& operator=(Impl&&) = delete;
    ~Impl() {
        device->wait_idle();
        for (const Slot& slot : slots) {
            if (slot.pool != VK_NULL_HANDLE) {
                vkDestroyCommandPool(device->device(), slot.pool, nullptr);
            }
        }
    }

    [[nodiscard]] Result<> create_slots();
    /// The next slot, once the GPU is done with it, its commands begun and made to wait
    /// for whatever came before on the queue.
    [[nodiscard]] Result<u32> begin();
    /// Ends the slot's commands, makes the particles visible to drawing, and submits.
    [[nodiscard]] Result<> submit(u32 index);
    void record_pull(VkCommandBuffer cmd, const Cloud& cloud, VkDeviceAddress step, f32 kick) const;
};

Result<> ParticleSolver::Impl::create_slots() {
    const VkDevice vk = device->device();
    for (u32 i = 0; i < slot_count; ++i) {
        Slot& slot = slots[i];
        VkCommandPoolCreateInfo pool{};
        pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool.queueFamilyIndex = device->graphics_queue().family;
        if (const VkResult r = vkCreateCommandPool(vk, &pool, nullptr, &slot.pool);
            r != VK_SUCCESS) {
            return rhi::vk_fail("vkCreateCommandPool", r);
        }
        VkCommandBufferAllocateInfo allocate{};
        allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocate.commandPool = slot.pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        if (const VkResult r = vkAllocateCommandBuffers(vk, &allocate, &slot.cmd);
            r != VK_SUCCESS) {
            return rhi::vk_fail("vkAllocateCommandBuffers", r);
        }
        device->set_debug_name(slot.cmd, std::format("Particle commands {}", i));
        auto steps =
            rhi::Buffer::create(*device, {.name = "Particle steps",
                                          .size = steps_per_submission * sizeof(StepData),
                                          .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                                   VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                          .memory = rhi::MemoryUsage::Upload});
        if (!steps) {
            return std::unexpected(std::move(steps.error()));
        }
        slot.steps = std::move(*steps);
    }
    return {};
}

Result<u32> ParticleSolver::Impl::begin() {
    const u32 index = next_slot;
    next_slot = (next_slot + 1) % slot_count;
    Slot& slot = slots[index];
    const Stopwatch waited;
    if (auto done = timeline->wait(slot.submitted); !done) {
        return std::unexpected(std::move(done.error()));
    }
    stats.waited_ms += waited.elapsed_seconds() * 1000.0;
    if (profiler.collect(index) && slot.recorded > 0) {
        stats.step_ms = profiler.frame_ms() / static_cast<f64>(slot.recorded);
    }
    slot.recorded = 0;
    PLATO_VK_VERIFY(vkResetCommandPool(device->device(), slot.pool, 0));
    VkCommandBufferBeginInfo info{};
    info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    PLATO_VK_VERIFY(vkBeginCommandBuffer(slot.cmd, &info));
    profiler.begin_frame(slot.cmd, index);
    device->begin_label(slot.cmd, "Particles");
    // Earlier steps' writes, and earlier frames still drawing from the buffers.
    barrier(slot.cmd,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_COPY_BIT,
            storage_access | VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    return index;
}

Result<> ParticleSolver::Impl::submit(u32 index) {
    Slot& slot = slots[index];
    barrier(slot.cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
            VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    device->end_label(slot.cmd);
    profiler.end_frame(slot.cmd);
    PLATO_VK_VERIFY(vkEndCommandBuffer(slot.cmd));

    const u64 value = timeline->next_value();
    const VkSemaphoreSubmitInfo signal =
        timeline->signal_info(value, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
    VkCommandBufferSubmitInfo commands{};
    commands.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    commands.commandBuffer = slot.cmd;
    VkSubmitInfo2 info{};
    info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    info.commandBufferInfoCount = 1;
    info.pCommandBufferInfos = &commands;
    info.signalSemaphoreInfoCount = 1;
    info.pSignalSemaphoreInfos = &signal;
    if (const VkResult r = vkQueueSubmit2(device->graphics_queue().queue, 1, &info, VK_NULL_HANDLE);
        r != VK_SUCCESS) {
        return rhi::vk_fail("vkQueueSubmit2", r);
    }
    slot.submitted = value;
    ++stats.submissions;
    return {};
}

void ParticleSolver::Impl::record_pull(VkCommandBuffer cmd, const Cloud& cloud,
                                       VkDeviceAddress step, f32 kick) const {
    const PullConstants constants{.places = cloud.places.device_address(),
                                  .motions = cloud.motions.device_address(),
                                  .step = step,
                                  .count = cloud.count,
                                  .pulling = cloud.pulling,
                                  .softening2 = cloud.softening2,
                                  .kick = kick};
    pull.dispatch(cmd, &constants, sizeof(constants), (cloud.count + group_size - 1) / group_size);
}

ParticleSolver::ParticleSolver(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
ParticleSolver::~ParticleSolver() = default;
ParticleSolver::ParticleSolver(ParticleSolver&& other) noexcept = default;
ParticleSolver& ParticleSolver::operator=(ParticleSolver&& other) noexcept = default;

Result<ParticleSolver> ParticleSolver::create(const rhi::Device& device,
                                              const std::filesystem::path& shader_directory) {
    const std::filesystem::path directory =
        shader_directory.empty() ? executable_directory() / "shaders" : shader_directory;
    auto impl = std::make_unique<Impl>(device);
    const auto load = [&](std::string_view name, std::string_view entry,
                          u32 constants) -> Result<rhi::ComputePipeline> {
        auto code = rhi::load_spirv(directory / std::format("{}.spv", name));
        if (!code) {
            return std::unexpected(std::move(code.error()));
        }
        // The pipeline keeps what it needs of the module.
        const auto shader = rhi::ShaderModule::create(device, *code, name);
        if (!shader) {
            return std::unexpected(shader.error());
        }
        auto pipeline = rhi::ComputePipeline::create(
            device, {.name = name, .stage = {.module = &*shader, .entry_point = entry}});
        if (pipeline && pipeline->push_constants().size != constants) {
            return fail(ErrorCode::InvalidData,
                        "{} has {} bytes of push constants; the C++ side has {}", name,
                        pipeline->push_constants().size, constants);
        }
        return pipeline;
    };
    auto drift = load("particle_drift", "drift_main", sizeof(DriftConstants));
    if (!drift) {
        return std::unexpected(std::move(drift.error()));
    }
    impl->drift = std::move(*drift);
    auto pull = load("particle_pull", "pull_main", sizeof(PullConstants));
    if (!pull) {
        return std::unexpected(std::move(pull.error()));
    }
    impl->pull = std::move(*pull);
    auto timeline = rhi::Timeline::create(device, "Particle timeline");
    if (!timeline) {
        return std::unexpected(std::move(timeline.error()));
    }
    impl->timeline.emplace(std::move(*timeline));
    auto profiler = rhi::GpuProfiler::create(device, slot_count);
    if (!profiler) {
        return std::unexpected(std::move(profiler.error()));
    }
    impl->profiler = std::move(*profiler);
    if (auto created = impl->create_slots(); !created) {
        return std::unexpected(std::move(created.error()));
    }
    return ParticleSolver(std::move(impl));
}

Result<CloudId> ParticleSolver::add(const sim::ParticleStart& start, const CloudSettings& settings,
                                    const sim::ParticleStep& first) {
    if (start.particles.empty() || start.particles.size() > sim::max_particles ||
        start.pulling > start.particles.size()) {
        return fail(ErrorCode::InvalidArgument, "a cloud has 1 to {} particles, not {}",
                    sim::max_particles, start.particles.size());
    }
    if (!(settings.step > 0.0)) {
        return fail(ErrorCode::InvalidArgument, "a cloud's step must be above 0 s");
    }
    f64 extent = 0.0;
    for (const sim::Particle& particle : start.particles) {
        extent = std::max({extent, std::abs(particle.position.x), std::abs(particle.position.y),
                           std::abs(particle.position.z)});
    }
    Cloud cloud;
    cloud.count = static_cast<u32>(start.particles.size());
    cloud.pulling = start.pulling;
    cloud.step = settings.step;
    // A power of two: scaling by it rounds nothing.
    cloud.length = extent > 0.0 ? std::exp2(std::ceil(std::log2(extent))) : 1.0;
    const f64 softening = settings.softening / cloud.length;
    cloud.softening2 = static_cast<f32>(softening * softening);

    const u64 place_bytes = u64{cloud.count} * sizeof(render::ParticlePlace);
    const u64 motion_bytes = u64{cloud.count} * sizeof(render::ParticleMotion);
    constexpr VkBufferUsageFlags usage =
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
        VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    Impl& s = *impl_;
    auto places = rhi::Buffer::create(
        *s.device, {.name = "Particle places", .size = place_bytes, .usage = usage});
    if (!places) {
        return std::unexpected(std::move(places.error()));
    }
    auto motions = rhi::Buffer::create(
        *s.device, {.name = "Particle motions", .size = motion_bytes, .usage = usage});
    if (!motions) {
        return std::unexpected(std::move(motions.error()));
    }
    auto staging = rhi::Buffer::create(*s.device, {.name = "Particle upload",
                                                   .size = place_bytes + motion_bytes,
                                                   .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                                   .memory = rhi::MemoryUsage::Upload});
    if (!staging) {
        return std::unexpected(std::move(staging.error()));
    }
    cloud.places = std::move(*places);
    cloud.motions = std::move(*motions);

    std::vector<render::ParticlePlace> place_data(cloud.count);
    std::vector<render::ParticleMotion> motion_data(cloud.count);
    const f64 gm_scale = cloud.step * cloud.step / (cloud.length * cloud.length * cloud.length);
    for (u32 i = 0; i < cloud.count; ++i) {
        const sim::Particle& particle = start.particles[i];
        const dvec3 position = particle.position / cloud.length;
        const vec3 high(position);
        place_data[i] = {.position = high, .gm = static_cast<f32>(particle.gm * gm_scale)};
        motion_data[i] = {.velocity = vec3(particle.velocity * (cloud.step / cloud.length)),
                          .color = particle.color,
                          .low = vec3(position - dvec3(high))};
    }
    std::memcpy(staging->mapped().data(), place_data.data(), place_bytes);
    std::memcpy(staging->mapped().data() + place_bytes, motion_data.data(), motion_bytes);

    auto slot = s.begin();
    if (!slot) {
        return std::unexpected(std::move(slot.error()));
    }
    const VkCommandBuffer cmd = s.slots[*slot].cmd;
    const VkBufferCopy place_copy{.srcOffset = 0, .dstOffset = 0, .size = place_bytes};
    const VkBufferCopy motion_copy{.srcOffset = place_bytes, .dstOffset = 0, .size = motion_bytes};
    vkCmdCopyBuffer(cmd, staging->handle(), cloud.places.handle(), 1, &place_copy);
    vkCmdCopyBuffer(cmd, staging->handle(), cloud.motions.handle(), 1, &motion_copy);
    barrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, storage_access);
    const StepData data = to_units(first, cloud);
    std::memcpy(s.slots[*slot].steps.mapped().data(), &data, sizeof(data));
    s.record_pull(cmd, cloud, s.slots[*slot].steps.device_address(), 0.0F);
    if (auto submitted = s.submit(*slot); !submitted) {
        return std::unexpected(std::move(submitted.error()));
    }
    // Once, at the start: simpler than keeping the upload until it has been read.
    if (auto done = s.timeline->wait(s.slots[*slot].submitted); !done) {
        return std::unexpected(std::move(done.error()));
    }
    cloud.pulls = first.pulls.size();
    const CloudId id = s.next_id++;
    s.clouds.emplace(id, std::move(cloud));
    return id;
}

void ParticleSolver::remove(CloudId cloud) {
    if (const auto found = impl_->clouds.find(cloud); found != impl_->clouds.end()) {
        impl_->device->wait_idle();
        impl_->clouds.erase(found);
    }
}

bool ParticleSolver::has(CloudId cloud) const noexcept {
    return impl_->clouds.contains(cloud);
}

Result<> ParticleSolver::advance(CloudId id, std::span<const sim::ParticleStep> steps) {
    Impl& s = *impl_;
    const auto found = s.clouds.find(id);
    if (found == s.clouds.end()) {
        return fail(ErrorCode::NotFound, "no particle cloud {}", id);
    }
    Cloud& cloud = found->second;
    s.stats.waited_ms = 0.0;
    while (!steps.empty()) {
        cloud.pulls = steps.front().pulls.size();
        const f64 pairs = std::max(
            static_cast<f64>(cloud.count) * static_cast<f64>(cloud.pulling + cloud.pulls), 1.0);
        const f64 fit =
            std::clamp(pairs_per_submission / pairs, 1.0, static_cast<f64>(steps_per_submission));
        const usize now = std::min(steps.size(), static_cast<usize>(fit));
        auto index = s.begin();
        if (!index) {
            return std::unexpected(std::move(index.error()));
        }
        Slot& slot = s.slots[*index];
        const u32 groups = (cloud.count + group_size - 1) / group_size;
        for (usize i = 0; i < now; ++i) {
            const StepData data = to_units(steps[i], cloud);
            const u64 offset = i * sizeof(StepData);
            std::memcpy(slot.steps.mapped().data() + offset, &data, sizeof(data));
            const DriftConstants drift{.places = cloud.places.device_address(),
                                       .motions = cloud.motions.device_address(),
                                       .count = cloud.count};
            if (i > 0) {
                between_passes(slot.cmd);
            }
            s.drift.dispatch(slot.cmd, &drift, sizeof(drift), groups);
            between_passes(slot.cmd);
            s.record_pull(slot.cmd, cloud, slot.steps.device_address() + offset, 0.5F);
        }
        slot.recorded = now;
        if (auto submitted = s.submit(*index); !submitted) {
            return submitted;
        }
        s.stats.steps += now;
        steps = steps.subspan(now);
    }
    return {};
}

render::ParticleView ParticleSolver::view(CloudId id) const {
    const auto found = impl_->clouds.find(id);
    if (found == impl_->clouds.end()) {
        return {};
    }
    const Cloud& cloud = found->second;
    return {.places = cloud.places.device_address(),
            .motions = cloud.motions.device_address(),
            .count = cloud.count,
            .scale = cloud.length};
}

Result<std::vector<ParticleState>> ParticleSolver::read_back(CloudId id) {
    Impl& s = *impl_;
    const auto found = s.clouds.find(id);
    if (found == s.clouds.end()) {
        return fail(ErrorCode::NotFound, "no particle cloud {}", id);
    }
    const Cloud& cloud = found->second;
    const u64 place_bytes = cloud.places.size();
    const u64 motion_bytes = cloud.motions.size();
    auto buffer = rhi::Buffer::create(*s.device, {.name = "Particle readback",
                                                  .size = place_bytes + motion_bytes,
                                                  .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                  .memory = rhi::MemoryUsage::Readback});
    if (!buffer) {
        return std::unexpected(std::move(buffer.error()));
    }
    auto slot = s.begin();
    if (!slot) {
        return std::unexpected(std::move(slot.error()));
    }
    const VkCommandBuffer cmd = s.slots[*slot].cmd;
    const VkBufferCopy place_copy{.srcOffset = 0, .dstOffset = 0, .size = place_bytes};
    const VkBufferCopy motion_copy{.srcOffset = 0, .dstOffset = place_bytes, .size = motion_bytes};
    vkCmdCopyBuffer(cmd, cloud.places.handle(), buffer->handle(), 1, &place_copy);
    vkCmdCopyBuffer(cmd, cloud.motions.handle(), buffer->handle(), 1, &motion_copy);
    barrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
    if (auto submitted = s.submit(*slot); !submitted) {
        return std::unexpected(std::move(submitted.error()));
    }
    if (auto done = s.timeline->wait(s.slots[*slot].submitted); !done) {
        return std::unexpected(std::move(done.error()));
    }
    std::vector<render::ParticlePlace> places(cloud.count);
    std::vector<render::ParticleMotion> motions(cloud.count);
    std::memcpy(places.data(), buffer->mapped().data(), place_bytes);
    std::memcpy(motions.data(), buffer->mapped().data() + place_bytes, motion_bytes);
    std::vector<ParticleState> states(cloud.count);
    const f64 speed = cloud.length / cloud.step;
    for (u32 i = 0; i < cloud.count; ++i) {
        states[i] = {.position = cloud.length * (dvec3(places[i].position) + dvec3(motions[i].low)),
                     .velocity = speed * dvec3(motions[i].velocity),
                     .acceleration = speed / cloud.step * dvec3(motions[i].acceleration)};
    }
    return states;
}

SolverStats ParticleSolver::stats() const noexcept {
    return impl_->stats;
}

} // namespace plato::particles
