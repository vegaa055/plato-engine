// Choosing a GPU. Pure logic over a description of each GPU, so it is testable
// without hardware.
//
// Default rule: among GPUs that meet Plato's requirements, prefer discrete over
// integrated over everything else, then more device-local memory, then the order the
// driver listed them. Machines with a discrete and an integrated GPU (laptops, or the
// common NVIDIA + Intel desktop) therefore get the fast one, and a GPU that cannot run
// Vulkan 1.3 is never picked even if it is listed first.
//
// A preference overrides the type rule: pick by index, or by a name substring
// (`--gpu 2080`), or ask for the integrated GPU (to save power).
#pragma once

#include <plato/core/types.hpp>

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace plato::rhi {

enum class GpuType : u8 { Other, Integrated, Discrete, Virtual, Cpu };

[[nodiscard]] std::string_view to_string(GpuType type) noexcept;

struct GpuInfo {
    std::string name;
    GpuType type = GpuType::Other;
    u32 api_version = 0;
    u64 device_local_bytes = 0;
    bool suitable = false; ///< Meets every requirement (version, features, presentation).
    std::string unsuitable_reason;
};

struct GpuPreference {
    std::optional<u32> index{};  ///< Position in the driver's list. Wins if it is suitable.
    std::string name_contains{}; ///< Case-insensitive substring of the GPU name.
    bool prefer_integrated = false;
};

struct GpuChoice {
    usize index = 0;
    /// False when a preference could not be honoured (no match, or the match is
    /// unsuitable) and the default rule chose instead. The caller should warn.
    bool preference_honoured = true;
};

/// Index into `gpus` of the GPU to use, or nullopt if none is suitable.
[[nodiscard]] std::optional<GpuChoice> choose_gpu(std::span<const GpuInfo> gpus,
                                                  const GpuPreference& preference = {});

/// Parse a `--gpu` argument: a number is an index, anything else a name substring.
[[nodiscard]] GpuPreference parse_gpu_preference(std::string_view text);

} // namespace plato::rhi
