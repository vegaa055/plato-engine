// ShaderLibrary: loads compiled shaders by name and recompiles them while the program
// runs (hot reload).
//
// The build compiles every shader to <dir>/<name>.spv and writes a manifest naming
// the compiler, its arguments and each shader's source (cmake/PlatoShaders.cmake).
// With the manifest present, the library watches the sources and everything they
// import. When a file settles after a save, the shaders that depend on it are
// recompiled on a worker thread, using the build's exact command. Success replaces
// the module in place; poll() reports which shaders changed so their pipelines can be
// rebuilt. Failure logs the compiler's message and keeps the previous version, so a
// typo never takes the picture away.
//
// Hot-reloaded SPIR-V goes to <dir>/hot/, never over the build's output: the build
// stays the only authority over what ships, and the next build picks up the edit.
#pragma once

#include <plato/core/result.hpp>
#include <plato/rhi/shader.hpp>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace plato::rhi {
class Device;
}

namespace plato::render {

struct ShaderLibraryDesc {
    /// Where the compiled shaders and the manifest are. Empty: "shaders" next to the
    /// executable.
    std::filesystem::path directory{};
    /// Watch sources and recompile on change (needs the manifest and the compiler).
    bool hot_reload = true;
};

/// What the build recorded about how it compiled the shaders.
struct ShaderManifest {
    struct Shader {
        std::string name;
        std::filesystem::path source;
        /// To the compiler: those of its manifest (targets have FLAGS of their own).
        std::vector<std::string> arguments{};
    };
    std::filesystem::path compiler;
    std::vector<std::string> arguments{}; ///< as the file lists them, for all its shaders
    std::vector<std::filesystem::path> include_dirs{};
    std::vector<Shader> shaders{};
};

/// Parse a manifest written by plato_add_shaders (tab-separated lines).
[[nodiscard]] Result<ShaderManifest> parse_shader_manifest(std::string_view text);

/// The prerequisites listed in a Makefile-style dependency file (as slangc writes
/// with -depfile), with its escapes (`\:`, `\\`, `\ `) undone.
[[nodiscard]] std::vector<std::filesystem::path> parse_depfile(std::string_view text);

class ShaderLibrary {
public:
    [[nodiscard]] static Result<ShaderLibrary> create(const rhi::Device& device,
                                                      ShaderLibraryDesc desc);

    ~ShaderLibrary();
    ShaderLibrary(ShaderLibrary&& other) noexcept;
    ShaderLibrary& operator=(ShaderLibrary&& other) noexcept;
    ShaderLibrary(const ShaderLibrary&) = delete;
    ShaderLibrary& operator=(const ShaderLibrary&) = delete;

    /// The shader `name` (<dir>/<name>.spv), loaded on first use. The pointer stays
    /// valid for the library's lifetime; a hot reload replaces the module behind it.
    [[nodiscard]] Result<const rhi::ShaderModule*> load(std::string_view name);

    /// Call once per frame (cheap: the disk is checked four times a second). Returns
    /// the names of shaders that were recompiled and replaced since the last call.
    [[nodiscard]] std::vector<std::string> poll();

    /// Whether sources are being watched.
    [[nodiscard]] bool hot_reload() const noexcept;
    [[nodiscard]] const std::filesystem::path& directory() const noexcept;
    /// Successful and failed recompiles so far.
    [[nodiscard]] u32 reloads() const noexcept;
    [[nodiscard]] u32 failed_reloads() const noexcept;

private:
    struct Impl;
    explicit ShaderLibrary(std::unique_ptr<Impl> impl) noexcept;
    std::unique_ptr<Impl> impl_;
};

} // namespace plato::render
