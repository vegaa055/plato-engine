#include <plato/core/file.hpp>
#include <plato/rhi/device.hpp>
#include <plato/rhi/shader.hpp>

#include <algorithm>
#include <cstring>
#include <utility>

#include <spirv_reflect.h>

namespace plato::rhi {
namespace {

constexpr u32 spirv_magic = 0x07230203;

std::string_view to_string(SpvReflectResult result) noexcept {
    switch (result) {
    case SPV_REFLECT_RESULT_SUCCESS: return "success";
    case SPV_REFLECT_RESULT_ERROR_PARSE_FAILED: return "parse failed";
    case SPV_REFLECT_RESULT_ERROR_ALLOC_FAILED: return "out of memory";
    case SPV_REFLECT_RESULT_ERROR_SPIRV_INVALID_CODE_SIZE: return "invalid code size";
    case SPV_REFLECT_RESULT_ERROR_SPIRV_INVALID_MAGIC_NUMBER: return "invalid magic number";
    case SPV_REFLECT_RESULT_ERROR_SPIRV_UNEXPECTED_EOF: return "unexpected end of code";
    default: return "invalid SPIR-V";
    }
}

/// Frees the SPIRV-Reflect module on every return path.
class ReflectModule {
public:
    explicit ReflectModule(std::span<const u32> code) noexcept
        : result_(spvReflectCreateShaderModule2(SPV_REFLECT_MODULE_FLAG_NO_COPY, code.size_bytes(),
                                                code.data(), &module_)) {}
    ~ReflectModule() {
        if (result_ == SPV_REFLECT_RESULT_SUCCESS) {
            spvReflectDestroyShaderModule(&module_);
        }
    }
    ReflectModule(const ReflectModule&) = delete;
    ReflectModule& operator=(const ReflectModule&) = delete;
    ReflectModule(ReflectModule&&) = delete;
    ReflectModule& operator=(ReflectModule&&) = delete;

    [[nodiscard]] SpvReflectResult result() const noexcept { return result_; }
    [[nodiscard]] const SpvReflectShaderModule* get() const noexcept { return &module_; }

private:
    SpvReflectShaderModule module_{};
    SpvReflectResult result_;
};

std::string name_or_empty(const char* name) {
    return name != nullptr ? std::string(name) : std::string();
}

/// The numeric values of SpvReflect's enums are the Vulkan ones.
VkShaderStageFlagBits to_vk(SpvReflectShaderStageFlagBits stage) noexcept {
    return static_cast<VkShaderStageFlagBits>(stage);
}

template <class T, class Enumerate>
Result<std::vector<T*>> enumerate(const char* what, Enumerate&& call) {
    u32 count = 0;
    if (const SpvReflectResult r = call(&count, nullptr); r != SPV_REFLECT_RESULT_SUCCESS) {
        return fail(ErrorCode::InvalidData, "reflecting {}: {}", what, to_string(r));
    }
    std::vector<T*> items(count);
    if (const SpvReflectResult r = call(&count, items.data()); r != SPV_REFLECT_RESULT_SUCCESS) {
        return fail(ErrorCode::InvalidData, "reflecting {}: {}", what, to_string(r));
    }
    return items;
}

Result<void> reflect_entry_point(const SpvReflectShaderModule& module,
                                 const SpvReflectEntryPoint& entry, ShaderReflection& out) {
    const VkShaderStageFlagBits stage = to_vk(entry.shader_stage);
    out.entry_points.push_back({.name = entry.name, .stage = stage});

    // Push constants.
    auto blocks = enumerate<SpvReflectBlockVariable>(
        "push constants", [&](u32* n, SpvReflectBlockVariable** p) {
            return spvReflectEnumerateEntryPointPushConstantBlocks(&module, entry.name, n, p);
        });
    if (!blocks) {
        return std::unexpected(blocks.error());
    }
    for (const SpvReflectBlockVariable* block : *blocks) {
        PushConstantBlock& pc = out.push_constants;
        // The range runs from byte 0 to the end of the last member.
        u32 size = block->padded_size;
        for (u32 m = 0; m < block->member_count; ++m) {
            const SpvReflectBlockVariable& member = block->members[m];
            size = std::max(size, member.absolute_offset + member.padded_size);
        }
        if (pc.size == 0) {
            pc.name = name_or_empty(block->name);
            pc.size = size;
            for (u32 m = 0; m < block->member_count; ++m) {
                const SpvReflectBlockVariable& member = block->members[m];
                pc.members.push_back({.name = name_or_empty(member.name),
                                      .offset = member.offset,
                                      .size = member.size});
            }
        } else {
            pc.size = std::max(pc.size, size);
        }
        pc.stages |= stage_flags(stage);
    }

    // Descriptor bindings, merged across entry points.
    auto bindings = enumerate<SpvReflectDescriptorBinding>(
        "bindings", [&](u32* n, SpvReflectDescriptorBinding** p) {
            return spvReflectEnumerateEntryPointDescriptorBindings(&module, entry.name, n, p);
        });
    if (!bindings) {
        return std::unexpected(bindings.error());
    }
    for (const SpvReflectDescriptorBinding* binding : *bindings) {
        u32 count = 1;
        for (u32 d = 0; d < binding->array.dims_count; ++d) {
            count *= binding->array.dims[d];
        }
        const auto type = static_cast<VkDescriptorType>(binding->descriptor_type);
        auto existing = std::ranges::find_if(out.bindings, [&](const DescriptorBinding& b) {
            return b.set == binding->set && b.binding == binding->binding;
        });
        if (existing == out.bindings.end()) {
            out.bindings.push_back({.name = name_or_empty(binding->name),
                                    .set = binding->set,
                                    .binding = binding->binding,
                                    .type = type,
                                    .count = count,
                                    .stages = stage_flags(stage)});
        } else if (existing->type != type || existing->count != count) {
            return fail(ErrorCode::InvalidData,
                        "set {} binding {} is declared differently by two entry points",
                        binding->set, binding->binding);
        } else {
            existing->stages |= stage_flags(stage);
        }
    }

    // Vertex inputs (vertex stage only; built-ins have no location to fill).
    if (stage == VK_SHADER_STAGE_VERTEX_BIT) {
        auto inputs = enumerate<SpvReflectInterfaceVariable>(
            "inputs", [&](u32* n, SpvReflectInterfaceVariable** p) {
                return spvReflectEnumerateEntryPointInputVariables(&module, entry.name, n, p);
            });
        if (!inputs) {
            return std::unexpected(inputs.error());
        }
        for (const SpvReflectInterfaceVariable* input : *inputs) {
            if ((input->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN) != 0) {
                continue;
            }
            const VertexInput vertex_input{.name = name_or_empty(input->name),
                                           .location = input->location,
                                           .format = static_cast<VkFormat>(input->format)};
            out.vertex_inputs.push_back(vertex_input);
            out.entry_points.back().vertex_inputs.push_back(vertex_input);
        }
        std::ranges::sort(out.entry_points.back().vertex_inputs, {}, &VertexInput::location);
    }
    return {};
}

} // namespace

const ShaderEntryPoint* ShaderReflection::find_entry_point(std::string_view name) const {
    const auto it = std::ranges::find_if(entry_points,
                                         [&](const ShaderEntryPoint& e) { return e.name == name; });
    return it != entry_points.end() ? &*it : nullptr;
}

const ShaderEntryPoint* ShaderReflection::find_entry_point(VkShaderStageFlagBits stage) const {
    const auto it = std::ranges::find_if(
        entry_points, [&](const ShaderEntryPoint& e) { return e.stage == stage; });
    return it != entry_points.end() ? &*it : nullptr;
}

Result<ShaderReflection> reflect_spirv(std::span<const u32> code) {
    if (code.empty() || code[0] != spirv_magic) {
        return fail(ErrorCode::InvalidData, "not SPIR-V (bad magic number)");
    }
    const ReflectModule module(code);
    if (module.result() != SPV_REFLECT_RESULT_SUCCESS) {
        return fail(ErrorCode::InvalidData, "SPIR-V reflection failed: {}",
                    to_string(module.result()));
    }

    ShaderReflection reflection;
    const SpvReflectShaderModule& m = *module.get();
    for (u32 i = 0; i < m.entry_point_count; ++i) {
        if (auto done = reflect_entry_point(m, m.entry_points[i], reflection); !done) {
            return std::unexpected(done.error());
        }
    }
    std::ranges::sort(reflection.bindings,
                      [](const DescriptorBinding& a, const DescriptorBinding& b) {
                          return std::pair(a.set, a.binding) < std::pair(b.set, b.binding);
                      });
    std::ranges::sort(reflection.vertex_inputs, {}, &VertexInput::location);
    return reflection;
}

Result<std::vector<u32>> load_spirv(const std::filesystem::path& file) {
    auto bytes = files::read_bytes(file);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    if (bytes->empty() || bytes->size() % sizeof(u32) != 0) {
        return fail(ErrorCode::InvalidData, "{}: size {} is not a whole number of SPIR-V words",
                    file.string(), bytes->size());
    }
    std::vector<u32> words(bytes->size() / sizeof(u32));
    std::memcpy(words.data(), bytes->data(), bytes->size());
    if (words[0] != spirv_magic) {
        return fail(ErrorCode::InvalidData, "{}: not SPIR-V (bad magic number)", file.string());
    }
    return words;
}

Result<ShaderModule> ShaderModule::create(const Device& device, std::span<const u32> code,
                                          std::string_view name) {
    auto reflection = reflect_spirv(code);
    if (!reflection) {
        return fail(reflection.error().code, "shader '{}': {}", name, reflection.error().message);
    }

    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = code.size_bytes();
    info.pCode = code.data();
    ShaderModule shader;
    if (const VkResult r = vkCreateShaderModule(device.device(), &info, nullptr, &shader.module_);
        r != VK_SUCCESS) {
        return vk_fail("vkCreateShaderModule", r);
    }
    shader.device_ = device.device();
    shader.reflection_ = std::move(*reflection);
    shader.name_ = name;
    device.set_debug_name(shader.module_, name);
    return shader;
}

ShaderModule::~ShaderModule() {
    destroy();
}

ShaderModule::ShaderModule(ShaderModule&& other) noexcept
    : device_(std::exchange(other.device_, VK_NULL_HANDLE))
    , module_(std::exchange(other.module_, VK_NULL_HANDLE))
    , reflection_(std::move(other.reflection_))
    , name_(std::move(other.name_)) {}

ShaderModule& ShaderModule::operator=(ShaderModule&& other) noexcept {
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        module_ = std::exchange(other.module_, VK_NULL_HANDLE);
        reflection_ = std::move(other.reflection_);
        name_ = std::move(other.name_);
    }
    return *this;
}

void ShaderModule::destroy() noexcept {
    if (module_ != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device_, module_, nullptr);
        module_ = VK_NULL_HANDLE;
    }
}

std::string_view to_string(VkShaderStageFlagBits stage) noexcept {
    switch (stage) {
    case VK_SHADER_STAGE_VERTEX_BIT: return "vertex";
    case VK_SHADER_STAGE_FRAGMENT_BIT: return "fragment";
    case VK_SHADER_STAGE_COMPUTE_BIT: return "compute";
    case VK_SHADER_STAGE_GEOMETRY_BIT: return "geometry";
    case VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT: return "tessellation control";
    case VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT: return "tessellation evaluation";
    case VK_SHADER_STAGE_TASK_BIT_EXT: return "task";
    case VK_SHADER_STAGE_MESH_BIT_EXT: return "mesh";
    default: return "unknown stage";
    }
}

} // namespace plato::rhi
