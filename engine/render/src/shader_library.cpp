#include <plato/core/file.hpp>
#include <plato/core/file_watcher.hpp>
#include <plato/core/log.hpp>
#include <plato/core/profile.hpp>
#include <plato/core/time.hpp>
#include <plato/platform/os.hpp>
#include <plato/render/shader_library.hpp>
#include <plato/rhi/device.hpp>

#include <algorithm>
#include <chrono>
#include <future>
#include <map>
#include <set>
#include <system_error>
#include <utility>

namespace plato::render {
namespace fs = std::filesystem;
namespace {

constexpr f64 poll_interval_seconds = 0.25;

/// slangc writes <output>.d next to each output.
fs::path depfile_path(fs::path spirv) {
    spirv += ".d";
    return spirv;
}

/// One spelling per file, so paths from the manifest, depfiles and directory scans
/// compare equal.
std::string path_key(const fs::path& path) {
    std::error_code error;
    fs::path canonical = fs::weakly_canonical(path, error);
    if (error) {
        canonical = path.lexically_normal();
    }
    canonical.make_preferred();
    return canonical.string();
}

std::vector<std::string_view> split(std::string_view text, char separator) {
    std::vector<std::string_view> parts;
    usize start = 0;
    while (true) {
        const usize end = text.find(separator, start);
        parts.push_back(text.substr(start, end == std::string_view::npos ? end : end - start));
        if (end == std::string_view::npos) {
            return parts;
        }
        start = end + 1;
    }
}

struct CompileJob {
    std::string name;
    std::vector<std::string> command;
    fs::path output;
    fs::path depfile;
};

struct CompileResult {
    std::string name;
    bool succeeded = false;
    std::string message; ///< Compiler output, or why it could not run.
    fs::path output;
    fs::path depfile;
    f64 seconds = 0.0;
};

/// Runs on the worker thread: only processes and files, never Vulkan.
std::vector<CompileResult> compile_all(std::vector<CompileJob> jobs) {
    PLATO_PROFILE_THREAD_NAME("Shader compiler");
    std::vector<CompileResult> results;
    for (CompileJob& job : jobs) {
        PLATO_PROFILE_ZONE("Compile shader");
        const Stopwatch timer;
        CompileResult result{.name = job.name,
                             .succeeded = false,
                             .message = {},
                             .output = job.output,
                             .depfile = job.depfile,
                             .seconds = 0.0};
        std::error_code error;
        fs::create_directories(job.output.parent_path(), error);
        auto ran = run_process(job.command);
        if (!ran) {
            result.message = ran.error().message;
        } else {
            result.succeeded = ran->exit_code == 0;
            result.message = std::move(ran->output);
        }
        result.seconds = timer.elapsed_seconds();
        results.push_back(std::move(result));
    }
    return results;
}

} // namespace

Result<ShaderManifest> parse_shader_manifest(std::string_view text) {
    ShaderManifest manifest;
    for (std::string_view line : split(text, '\n')) {
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (line.empty()) {
            continue;
        }
        const std::vector<std::string_view> fields = split(line, '\t');
        const std::string_view kind = fields[0];
        if (kind == "compiler" && fields.size() == 2) {
            manifest.compiler = fs::path(fields[1]);
        } else if (kind == "arg" && fields.size() == 2) {
            manifest.arguments.emplace_back(fields[1]);
        } else if (kind == "include" && fields.size() == 2) {
            manifest.include_dirs.emplace_back(fields[1]);
        } else if (kind == "shader" && fields.size() == 3) {
            manifest.shaders.push_back(
                {.name = std::string(fields[1]), .source = fs::path(fields[2])});
        } else {
            return fail(ErrorCode::InvalidData, "shader manifest: unexpected line '{}'", line);
        }
    }
    if (manifest.compiler.empty()) {
        return fail(ErrorCode::InvalidData, "shader manifest names no compiler");
    }
    for (ShaderManifest::Shader& shader : manifest.shaders) {
        shader.arguments = manifest.arguments;
    }
    return manifest;
}

std::vector<fs::path> parse_depfile(std::string_view text) {
    std::vector<std::string> tokens;
    std::string current;
    const auto finish = [&] {
        if (!current.empty()) {
            tokens.push_back(std::move(current));
            current.clear();
        }
    };
    for (usize i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\\' && i + 1 < text.size()) {
            const char next = text[i + 1];
            if (next == ':' || next == '\\' || next == ' ' || next == '#') {
                current.push_back(next);
                ++i;
                continue;
            }
            if (next == '\n' || next == '\r') { // line continuation
                finish();
                ++i;
                continue;
            }
        }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            finish();
        } else {
            current.push_back(c);
        }
    }
    finish();

    // The first token is the target ("out.spv:", or "out.spv" then ":").
    std::vector<fs::path> prerequisites;
    bool after_target = false;
    for (const std::string& token : tokens) {
        if (!after_target) {
            if (token == ":" || token.back() == ':') {
                after_target = true;
            }
            continue;
        }
        if (token != ":") {
            prerequisites.emplace_back(token);
        }
    }
    return prerequisites;
}

struct ShaderLibrary::Impl {
    const rhi::Device* device = nullptr;
    fs::path directory;
    std::map<std::string, std::unique_ptr<rhi::ShaderModule>, std::less<>> modules;

    // Hot reload.
    bool hot_reload = false;
    ShaderManifest manifest;
    FileWatcher watcher;
    std::set<std::string> watched; ///< path_key of every watched file
    /// path_key of a file -> the shaders that read it.
    std::map<std::string, std::set<std::string>> dependents;
    Stopwatch since_poll;
    std::set<std::string> queued; ///< Shaders to recompile once the worker is free.
    std::set<std::string> ready;  ///< Compiled again before they were first loaded.
    std::future<std::vector<CompileResult>> compiling;
    u32 reloads = 0;
    u32 failed_reloads = 0;

    [[nodiscard]] fs::path spirv_path(std::string_view name) const {
        return directory / (std::string(name) + ".spv");
    }
    [[nodiscard]] fs::path hot_path(std::string_view name) const {
        return directory / "hot" / (std::string(name) + ".spv");
    }

    void watch(const fs::path& file) {
        if (watched.insert(path_key(file)).second) {
            watcher.watch_file(file);
        }
    }

    /// Record that `shader` reads each file in `depfile` (and its own source).
    void learn_dependencies(const std::string& shader, const fs::path& source,
                            const fs::path& depfile) {
        dependents[path_key(source)].insert(shader);
        watch(source);
        auto text = files::read_text(depfile);
        if (!text) {
            return; // no depfile: the source and include folders are still watched
        }
        for (const fs::path& dependency : parse_depfile(*text)) {
            dependents[path_key(dependency)].insert(shader);
            watch(dependency);
        }
    }

    void start_hot_reload(ShaderManifest parsed) {
        manifest = std::move(parsed);
        for (const fs::path& dir : manifest.include_dirs) {
            watcher.watch_directory(dir, ".slang");
        }
        for (const ShaderManifest::Shader& shader : manifest.shaders) {
            learn_dependencies(shader.name, shader.source, depfile_path(spirv_path(shader.name)));
        }
        hot_reload = true;
        PLATO_LOG_INFO("Shader hot reload on: watching {} files for {} shaders",
                       watcher.watched_count(), manifest.shaders.size());
        queue_stale_shaders();
    }

    /// Sources edited after the last build (or while the program was starting) would
    /// otherwise go unnoticed until the next save: recompile those shaders now.
    void queue_stale_shaders() {
        for (const auto& [file, shaders] : dependents) {
            const std::optional<FileStamp> source = file_stamp(fs::path(file));
            if (!source) {
                continue;
            }
            for (const std::string& shader : shaders) {
                const std::optional<FileStamp> built = file_stamp(spirv_path(shader));
                if (built && source->modified <= built->modified) {
                    continue;
                }
                if (queued.insert(shader).second) {
                    PLATO_LOG_INFO("Shader '{}' is older than its sources; recompiling", shader);
                }
            }
        }
    }

    [[nodiscard]] const ShaderManifest::Shader* find_shader(std::string_view name) const {
        const auto it = std::ranges::find_if(
            manifest.shaders, [&](const ShaderManifest::Shader& s) { return s.name == name; });
        return it != manifest.shaders.end() ? &*it : nullptr;
    }

    [[nodiscard]] CompileJob make_job(const ShaderManifest::Shader& shader) const {
        CompileJob job{.name = shader.name,
                       .command = {},
                       .output = hot_path(shader.name),
                       .depfile = depfile_path(hot_path(shader.name))};
        job.command.push_back(manifest.compiler.string());
        job.command.push_back(shader.source.string());
        job.command.insert(job.command.end(), shader.arguments.begin(), shader.arguments.end());
        for (const fs::path& dir : manifest.include_dirs) {
            job.command.emplace_back("-I");
            job.command.push_back(dir.string());
        }
        job.command.emplace_back("-o");
        job.command.push_back(job.output.string());
        job.command.emplace_back("-depfile");
        job.command.push_back(job.depfile.string());
        return job;
    }

    void queue_changes(const std::vector<fs::path>& changed) {
        for (const fs::path& file : changed) {
            const auto it = dependents.find(path_key(file));
            if (it != dependents.end()) {
                queued.insert(it->second.begin(), it->second.end());
                continue;
            }
            // A new file in an include folder that nothing imports yet: cheap to ignore,
            // and the shader that starts importing it will be edited (and so rebuilt).
            PLATO_LOG_DEBUG("Shader file {} changed; no shader uses it", file.string());
        }
    }

    void start_compiles() {
        if (queued.empty() || compiling.valid()) {
            return;
        }
        std::vector<CompileJob> jobs;
        for (const std::string& name : queued) {
            if (const ShaderManifest::Shader* shader = find_shader(name)) {
                jobs.push_back(make_job(*shader));
            }
        }
        queued.clear();
        compiling = std::async(std::launch::async, compile_all, std::move(jobs));
    }

    /// Swap in what the worker built. Returns the shaders that changed.
    std::vector<std::string> finish_compiles() {
        std::vector<std::string> replaced;
        if (!compiling.valid() ||
            compiling.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return replaced;
        }
        for (CompileResult& result : compiling.get()) {
            if (!result.succeeded) {
                ++failed_reloads;
                PLATO_LOG_ERROR("Shader '{}' failed to compile; keeping the previous version:\n{}",
                                result.name, result.message);
                continue;
            }
            if (const ShaderManifest::Shader* shader = find_shader(result.name)) {
                learn_dependencies(result.name, shader->source, result.depfile);
            }
            if (!modules.contains(result.name)) {
                PLATO_LOG_DEBUG("Shader '{}' compiled; not in use yet", result.name);
                ready.insert(result.name);
                continue;
            }
            if (replace(result.name, result.output)) {
                ++reloads;
                replaced.push_back(result.name);
                PLATO_LOG_INFO("Shader '{}' reloaded ({:.2f} s)", result.name, result.seconds);
            } else {
                ++failed_reloads;
            }
        }
        return replaced;
    }

    /// Load `file` over the loaded module `name`. False (logged) on failure.
    bool replace(const std::string& name, const fs::path& file) {
        auto code = rhi::load_spirv(file);
        if (!code) {
            PLATO_LOG_ERROR("Shader '{}': {}", name, code.error());
            return false;
        }
        auto module = rhi::ShaderModule::create(*device, *code, name);
        if (!module) {
            PLATO_LOG_ERROR("Shader '{}': {}", name, module.error());
            return false;
        }
        // Pipelines keep no reference to their modules once built, so the old one can go
        // at once. Moving into the same object keeps callers' pointers valid.
        *modules.at(name) = std::move(*module);
        return true;
    }
};

Result<ShaderLibrary> ShaderLibrary::create(const rhi::Device& device, ShaderLibraryDesc desc) {
    auto impl = std::make_unique<Impl>();
    impl->device = &device;
    impl->directory =
        desc.directory.empty() ? executable_directory() / "shaders" : std::move(desc.directory);

    if (desc.hot_reload) {
        // Any *.manifest in the directory: one per shader target in the build.
        std::error_code error;
        std::vector<fs::path> manifests;
        for (const auto& entry : fs::directory_iterator(impl->directory, error)) {
            if (entry.path().extension() == ".manifest") {
                manifests.push_back(entry.path());
            }
        }
        ShaderManifest combined;
        for (const fs::path& file : manifests) {
            auto text = files::read_text(file);
            if (!text) {
                PLATO_LOG_WARN("Ignoring shader manifest {}: {}", file.string(), text.error());
                continue;
            }
            auto parsed = parse_shader_manifest(*text);
            if (!parsed) {
                PLATO_LOG_WARN("Ignoring shader manifest {}: {}", file.string(), parsed.error());
                continue;
            }
            if (!fs::exists(parsed->compiler, error)) {
                PLATO_LOG_WARN("Shader hot reload off: compiler {} not found",
                               parsed->compiler.string());
                manifests.clear();
                break;
            }
            combined.compiler = parsed->compiler;
            combined.include_dirs.insert(combined.include_dirs.end(), parsed->include_dirs.begin(),
                                         parsed->include_dirs.end());
            combined.shaders.insert(combined.shaders.end(), parsed->shaders.begin(),
                                    parsed->shaders.end());
        }
        if (!combined.shaders.empty()) {
            impl->start_hot_reload(std::move(combined));
        } else if (manifests.empty()) {
            PLATO_LOG_INFO("Shader hot reload off: no shader manifest in {}",
                           impl->directory.string());
        }
    }
    return ShaderLibrary(std::move(impl));
}

ShaderLibrary::ShaderLibrary(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
ShaderLibrary::~ShaderLibrary() = default;
ShaderLibrary::ShaderLibrary(ShaderLibrary&& other) noexcept = default;
ShaderLibrary& ShaderLibrary::operator=(ShaderLibrary&& other) noexcept = default;

Result<const rhi::ShaderModule*> ShaderLibrary::load(std::string_view name) {
    Impl& lib = *impl_;
    if (const auto it = lib.modules.find(name); it != lib.modules.end()) {
        return it->second.get();
    }
    const std::string key(name);
    auto code =
        rhi::load_spirv(lib.ready.contains(key) ? lib.hot_path(name) : lib.spirv_path(name));
    if (!code) {
        return std::unexpected(code.error());
    }
    auto module = rhi::ShaderModule::create(*lib.device, *code, name);
    if (!module) {
        return std::unexpected(module.error());
    }
    const auto it =
        lib.modules.emplace(key, std::make_unique<rhi::ShaderModule>(std::move(*module))).first;
    return it->second.get();
}

std::vector<std::string> ShaderLibrary::poll() {
    Impl& lib = *impl_;
    if (!lib.hot_reload) {
        return {};
    }
    std::vector<std::string> replaced = lib.finish_compiles();
    if (lib.since_poll.elapsed_seconds() >= poll_interval_seconds) {
        lib.since_poll.reset();
        lib.queue_changes(lib.watcher.poll());
    }
    lib.start_compiles();
    return replaced;
}

bool ShaderLibrary::hot_reload() const noexcept {
    return impl_->hot_reload;
}

const fs::path& ShaderLibrary::directory() const noexcept {
    return impl_->directory;
}

u32 ShaderLibrary::reloads() const noexcept {
    return impl_->reloads;
}

u32 ShaderLibrary::failed_reloads() const noexcept {
    return impl_->failed_reloads;
}

} // namespace plato::render
