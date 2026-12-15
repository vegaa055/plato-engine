#include <plato/rhi/gpu_selection.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <tuple>

namespace plato::rhi {
namespace {

int type_rank(GpuType type, bool prefer_integrated) noexcept {
    switch (type) {
    case GpuType::Discrete: return prefer_integrated ? 3 : 4;
    case GpuType::Integrated: return prefer_integrated ? 4 : 3;
    case GpuType::Virtual: return 2;
    case GpuType::Other: return 1;
    case GpuType::Cpu: return 0; // software rendering: a last resort
    }
    return 0;
}

char lower(char c) noexcept {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

bool contains_ignoring_case(std::string_view haystack, std::string_view needle) noexcept {
    return !std::ranges::search(haystack, needle, {}, lower, lower).empty();
}

} // namespace

std::string_view to_string(GpuType type) noexcept {
    switch (type) {
    case GpuType::Other: return "other";
    case GpuType::Integrated: return "integrated";
    case GpuType::Discrete: return "discrete";
    case GpuType::Virtual: return "virtual";
    case GpuType::Cpu: return "CPU";
    }
    return "other";
}

std::optional<GpuChoice> choose_gpu(std::span<const GpuInfo> gpus,
                                    const GpuPreference& preference) {
    const bool has_explicit = preference.index.has_value() || !preference.name_contains.empty();

    // An explicit choice wins if it names a suitable GPU.
    if (preference.index && *preference.index < gpus.size() && gpus[*preference.index].suitable) {
        return GpuChoice{.index = *preference.index};
    }
    if (!preference.name_contains.empty()) {
        for (usize i = 0; i < gpus.size(); ++i) {
            if (gpus[i].suitable &&
                contains_ignoring_case(gpus[i].name, preference.name_contains)) {
                return GpuChoice{.index = i};
            }
        }
    }

    // Default rule: best type, then most memory, then driver order.
    std::optional<usize> best;
    for (usize i = 0; i < gpus.size(); ++i) {
        if (!gpus[i].suitable) {
            continue;
        }
        if (!best) {
            best = i;
            continue;
        }
        const GpuInfo& a = gpus[i];
        const GpuInfo& b = gpus[*best];
        const auto key = [&](const GpuInfo& g) {
            return std::tuple(type_rank(g.type, preference.prefer_integrated),
                              g.device_local_bytes);
        };
        if (key(a) > key(b)) {
            best = i;
        }
    }
    if (!best) {
        return std::nullopt;
    }
    return GpuChoice{.index = *best, .preference_honoured = !has_explicit};
}

GpuPreference parse_gpu_preference(std::string_view text) {
    GpuPreference preference;
    u32 index = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), index);
    if (!text.empty() && error == std::errc{} && end == text.data() + text.size()) {
        preference.index = index;
    } else if (text == "integrated") {
        preference.prefer_integrated = true;
    } else {
        preference.name_contains = std::string(text);
    }
    return preference;
}

} // namespace plato::rhi
