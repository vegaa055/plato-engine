#include <plato/rhi/device.hpp>
#include <plato/rhi/gpu_profiler.hpp>

#include <algorithm>
#include <utility>

namespace plato::rhi {
namespace {

constexpr u32 invalid_zone = ~0U;

} // namespace

Result<GpuProfiler> GpuProfiler::create(const Device& device, u32 frame_slots, u32 max_zones) {
    if (frame_slots == 0) {
        return fail(ErrorCode::InvalidArgument, "a GPU profiler needs at least one frame slot");
    }
    GpuProfiler profiler;
    profiler.slot_count_ = frame_slots;
    profiler.max_zones_ = max_zones;
    profiler.queries_per_slot_ = 2 + 2 * max_zones;
    profiler.slots_.resize(frame_slots);

    // Timestamps need a queue that keeps them, and a known tick length.
    u32 family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device.physical_device(), &family_count, nullptr);
    std::vector<VkQueueFamilyProperties> families(family_count);
    vkGetPhysicalDeviceQueueFamilyProperties(device.physical_device(), &family_count,
                                             families.data());
    const u32 family = device.graphics_queue().family;
    const u32 valid_bits = family < family_count ? families[family].timestampValidBits : 0;
    const f32 period = device.properties().limits.timestampPeriod;
    if (valid_bits == 0 || period <= 0.0F) {
        return profiler; // disabled
    }
    profiler.ns_per_tick_ = static_cast<f64>(period);
    profiler.tick_mask_ = valid_bits >= 64 ? ~u64{0} : (u64{1} << valid_bits) - 1;

    VkQueryPoolCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = frame_slots * profiler.queries_per_slot_;
    if (const VkResult r = vkCreateQueryPool(device.device(), &info, nullptr, &profiler.pool_);
        r != VK_SUCCESS) {
        return vk_fail("vkCreateQueryPool", r);
    }
    profiler.device_ = device.device();
    device.set_debug_name(profiler.pool_, "GPU profiler timestamps");
    profiler.raw_.resize(profiler.queries_per_slot_);
    return profiler;
}

GpuProfiler::~GpuProfiler() {
    destroy();
}

GpuProfiler::GpuProfiler(GpuProfiler&& other) noexcept
    : device_(std::exchange(other.device_, VK_NULL_HANDLE))
    , pool_(std::exchange(other.pool_, VK_NULL_HANDLE))
    , slot_count_(other.slot_count_)
    , max_zones_(other.max_zones_)
    , queries_per_slot_(other.queries_per_slot_)
    , ns_per_tick_(other.ns_per_tick_)
    , tick_mask_(other.tick_mask_)
    , current_(other.current_)
    , slots_(std::move(other.slots_))
    , raw_(std::move(other.raw_))
    , results_(std::move(other.results_))
    , frame_ms_(other.frame_ms_) {}

GpuProfiler& GpuProfiler::operator=(GpuProfiler&& other) noexcept {
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        pool_ = std::exchange(other.pool_, VK_NULL_HANDLE);
        slot_count_ = other.slot_count_;
        max_zones_ = other.max_zones_;
        queries_per_slot_ = other.queries_per_slot_;
        ns_per_tick_ = other.ns_per_tick_;
        tick_mask_ = other.tick_mask_;
        current_ = other.current_;
        slots_ = std::move(other.slots_);
        raw_ = std::move(other.raw_);
        results_ = std::move(other.results_);
        frame_ms_ = other.frame_ms_;
    }
    return *this;
}

void GpuProfiler::destroy() noexcept {
    if (pool_ != VK_NULL_HANDLE) {
        vkDestroyQueryPool(device_, pool_, nullptr);
        pool_ = VK_NULL_HANDLE;
    }
}

void GpuProfiler::begin_frame(VkCommandBuffer cmd, u32 slot) {
    if (!enabled() || slot >= slot_count_) {
        return;
    }
    current_ = slot;
    Slot& s = slots_[slot];
    s.zones.clear();
    s.recorded = false;
    vkCmdResetQueryPool(cmd, pool_, query(slot, 0), queries_per_slot_);
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool_, query(slot, 0));
}

u32 GpuProfiler::begin_zone(VkCommandBuffer cmd, std::string_view name) {
    if (!enabled()) {
        return invalid_zone;
    }
    Slot& s = slots_[current_];
    if (s.zones.size() >= max_zones_) {
        return invalid_zone;
    }
    const auto zone = static_cast<u32>(s.zones.size());
    s.zones.push_back({.name = name, .ended = false});
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool_,
                         query(current_, 2 + 2 * zone));
    return zone;
}

void GpuProfiler::end_zone(VkCommandBuffer cmd, u32 zone) {
    if (!enabled() || zone == invalid_zone) {
        return;
    }
    Slot& s = slots_[current_];
    if (zone >= s.zones.size() || s.zones[zone].ended) {
        return;
    }
    s.zones[zone].ended = true;
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool_,
                         query(current_, 3 + 2 * zone));
}

void GpuProfiler::end_frame(VkCommandBuffer cmd) {
    if (!enabled()) {
        return;
    }
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool_, query(current_, 1));
    slots_[current_].recorded = true;
}

bool GpuProfiler::collect(u32 slot) {
    if (!enabled() || slot >= slot_count_ || !slots_[slot].recorded) {
        return false;
    }
    Slot& s = slots_[slot];
    const auto count = 2 + 2 * static_cast<u32>(s.zones.size());
    // Every query written: the frame finished, so this never waits.
    if (const VkResult r =
            vkGetQueryPoolResults(device_, pool_, query(slot, 0), count, count * sizeof(u64),
                                  raw_.data(), sizeof(u64), VK_QUERY_RESULT_64_BIT);
        r != VK_SUCCESS) {
        return false;
    }
    const auto ms = [this](u64 begin, u64 end) {
        return static_cast<f64>((end - begin) & tick_mask_) * ns_per_tick_ * 1e-6;
    };
    frame_ms_ = ms(raw_[0], raw_[1]);
    results_.clear();
    for (usize i = 0; i < s.zones.size(); ++i) {
        if (!s.zones[i].ended) {
            continue;
        }
        const f64 took = ms(raw_[2 + 2 * i], raw_[3 + 2 * i]);
        const auto same = std::ranges::find(results_, s.zones[i].name, &GpuTiming::name);
        if (same != results_.end()) {
            same->milliseconds += took;
        } else {
            results_.push_back({.name = s.zones[i].name, .milliseconds = took});
        }
    }
    s.recorded = false; // collected once
    return true;
}

GpuScope::GpuScope(const Device& device, GpuProfiler* profiler, VkCommandBuffer cmd,
                   std::string_view name)
    : device_(&device)
    , profiler_(profiler)
    , cmd_(cmd) {
    device.begin_label(cmd, name);
    if (profiler_ != nullptr) {
        zone_ = profiler_->begin_zone(cmd, name);
    }
}

GpuScope::~GpuScope() {
    if (profiler_ != nullptr) {
        profiler_->end_zone(cmd_, zone_);
    }
    device_->end_label(cmd_);
}

} // namespace plato::rhi
