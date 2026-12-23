// Shaders: SPIR-V modules and what they declare.
//
// Layouts are read from the compiled code (SPIRV-Reflect), never written out by hand:
// the shader is the single source of truth for its descriptor bindings, push
// constants and vertex inputs. C++ code that fills those checks its side against the
// reflection instead of repeating it.
#pragma once

#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/rhi/vulkan.hpp>

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace plato::rhi {

class Device;

struct PushConstantMember {
    std::string name;
    u32 offset = 0; ///< From the start of the block, in bytes.
    u32 size = 0;
};

/// The push-constant block. One per module; Vulkan allows one per pipeline stage, and
/// Plato uses one shared block per pipeline.
struct PushConstantBlock {
    std::string name;
    u32 size = 0;                  ///< Bytes, from offset 0.
    VkShaderStageFlags stages = 0; ///< The entry points that read it.
    std::vector<PushConstantMember> members{};
};

struct DescriptorBinding {
    std::string name;
    u32 set = 0;
    u32 binding = 0;
    VkDescriptorType type = VK_DESCRIPTOR_TYPE_MAX_ENUM;
    u32 count = 1;                 ///< Array size; 0 for a runtime-sized one (a TextureTable).
    VkShaderStageFlags stages = 0; ///< The entry points that use it.
};

struct VertexInput {
    std::string name;
    u32 location = 0;
    VkFormat format = VK_FORMAT_UNDEFINED;
};

struct ShaderEntryPoint {
    std::string name; ///< As written in the source (vs_main, fs_main, ...).
    VkShaderStageFlagBits stage = VK_SHADER_STAGE_ALL;
    /// A vertex entry point's own inputs (built-ins excluded), sorted by location.
    std::vector<VertexInput> vertex_inputs{};
};

struct ShaderReflection {
    std::vector<ShaderEntryPoint> entry_points{};
    /// Empty `name` and zero `size` when no entry point uses push constants.
    PushConstantBlock push_constants{};
    /// Sorted by (set, binding). A binding used by several entry points appears once.
    std::vector<DescriptorBinding> bindings{};
    /// Inputs of the vertex entry points (built-ins such as SV_VertexID excluded),
    /// sorted by location. A module with several vertex entry points lists them all
    /// here; each ShaderEntryPoint has its own.
    std::vector<VertexInput> vertex_inputs{};

    [[nodiscard]] const ShaderEntryPoint* find_entry_point(std::string_view name) const;
    [[nodiscard]] const ShaderEntryPoint* find_entry_point(VkShaderStageFlagBits stage) const;
};

/// Read the layout a SPIR-V module declares. Needs no GPU.
[[nodiscard]] Result<ShaderReflection> reflect_spirv(std::span<const u32> code);

/// Read a .spv file into 32-bit words, checking its size and magic number.
[[nodiscard]] Result<std::vector<u32>> load_spirv(const std::filesystem::path& file);

/// A VkShaderModule plus its reflection. Move-only; destroys the module.
class ShaderModule {
public:
    [[nodiscard]] static Result<ShaderModule>
    create(const Device& device, std::span<const u32> code, std::string_view name);

    ShaderModule() = default;
    ~ShaderModule();
    ShaderModule(const ShaderModule&) = delete;
    ShaderModule& operator=(const ShaderModule&) = delete;
    ShaderModule(ShaderModule&& other) noexcept;
    ShaderModule& operator=(ShaderModule&& other) noexcept;

    [[nodiscard]] VkShaderModule handle() const noexcept { return module_; }
    [[nodiscard]] const ShaderReflection& reflection() const noexcept { return reflection_; }
    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    [[nodiscard]] explicit operator bool() const noexcept { return module_ != VK_NULL_HANDLE; }

private:
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkShaderModule module_ = VK_NULL_HANDLE;
    ShaderReflection reflection_{};
    std::string name_;
};

[[nodiscard]] std::string_view to_string(VkShaderStageFlagBits stage) noexcept;

/// A single stage bit as a stage mask (the enum's underlying type is signed).
[[nodiscard]] constexpr VkShaderStageFlags stage_flags(VkShaderStageFlagBits stage) noexcept {
    return static_cast<VkShaderStageFlags>(stage);
}

} // namespace plato::rhi
