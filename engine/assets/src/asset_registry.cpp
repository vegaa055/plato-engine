#include <plato/assets/asset_registry.hpp>
#include <plato/core/file.hpp>
#include <plato/core/file_watcher.hpp>
#include <plato/core/log.hpp>
#include <plato/core/profile.hpp>
#include <plato/core/time.hpp>
#include <plato/reflect/json.hpp>
#include <plato/reflect/registry.hpp>

#include <algorithm>
#include <atomic>
#include <format>
#include <map>
#include <mutex>
#include <unordered_map>

namespace plato::assets {

namespace fs = std::filesystem;

namespace {

/// One spelling per file, so paths from scans and the watcher compare equal.
std::string path_key(const fs::path& path) {
    std::error_code error;
    fs::path canonical = fs::weakly_canonical(path, error);
    if (error) {
        canonical = path.lexically_normal();
    }
    canonical.make_preferred();
    return canonical.string();
}

struct Header {
    std::string name; ///< "$id"
    std::string type; ///< "$type", without the version
};

Result<Header> read_header(std::string_view text) {
    auto header = reflect::peek_json_header(text);
    if (!header) {
        return std::unexpected(std::move(header.error()));
    }
    const auto id = header->strings.find("$id");
    if (id == header->strings.end()) {
        return fail(ErrorCode::InvalidData, "no \"$id\" (the asset's name)");
    }
    if (!valid_asset_name(id->second)) {
        return fail(ErrorCode::InvalidData,
                    "invalid \"$id\" '{}': use letters, digits, '_' and '-' in dot-separated "
                    "parts",
                    id->second);
    }
    return Header{.name = id->second, .type = std::move(header->type.name)};
}

/// A load for a job: everything it needs, copied, so it never touches a Slot.
struct Job {
    u64 request = 0;
    AssetId id;
    std::string name;
    fs::path path;
    const reflect::TypeInfo* type = nullptr;
    detail::DecodeFn decode = nullptr;
};

struct Done {
    u64 request = 0;
    AssetId id;
    Result<std::shared_ptr<const void>> data;
};

/// Reads and decodes one file. Runs on any thread.
Result<std::shared_ptr<const void>> run(const Job& job) {
    auto text = files::read_text(job.path);
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    auto header = read_header(*text);
    if (!header) {
        return std::unexpected(std::move(header.error()));
    }
    if (header->name != job.name) {
        return fail(ErrorCode::InvalidData, "the file's \"$id\" is now '{}'", header->name);
    }
    return job.decode(*job.type, *text);
}

Job make_job(const detail::Slot& slot) {
    return Job{.request = slot.request,
               .id = slot.id,
               .name = slot.name,
               .path = slot.path,
               .type = slot.type,
               .decode = slot.decode};
}

} // namespace

bool valid_asset_name(std::string_view name) noexcept {
    if (name.empty() || name.front() == '.' || name.back() == '.') {
        return false;
    }
    char previous = 0;
    for (const char c : name) {
        const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool digit = c >= '0' && c <= '9';
        if (!letter && !digit && c != '_' && c != '-' && c != '.') {
            return false;
        }
        if (c == '.' && previous == '.') {
            return false;
        }
        previous = c;
    }
    return true;
}

fs::path find_asset_root(const fs::path& executable_dir, bool prefer_sources) {
    if (prefer_sources) {
        if (auto text = files::read_text(executable_dir / "assets.source")) {
            std::string_view line = *text;
            while (!line.empty() && (line.back() == '\n' || line.back() == '\r' ||
                                     line.back() == ' ' || line.back() == '\t')) {
                line.remove_suffix(1);
            }
            const fs::path source(line);
            std::error_code error;
            if (!line.empty() && fs::is_directory(source, error)) {
                return source;
            }
        }
    }
    return executable_dir / "assets";
}

// --- The registry's state ------------------------------------------------------------

struct AssetRegistry::Impl {
    struct Entry {
        AssetInfo info;
        std::weak_ptr<detail::Slot> slot; ///< expired when nobody holds the asset
    };

    const reflect::TypeRegistry* types = nullptr;
    fs::path root;
    bool hot_reload = false;
    f64 poll_interval = 0.25;

    std::unordered_map<AssetId, Entry> entries;
    std::map<std::string, AssetId> by_path; ///< path_key -> asset
    std::vector<Error> issues;
    FileWatcher watcher;
    Stopwatch since_poll;
    u64 next_request = 1;
    u64 loads = 0;
    u64 reloads = 0;
    u64 failures = 0;

    JobSystem* job_system = nullptr;
    std::vector<JobHandle> in_flight; ///< loads not yet known to have finished
    /// Shared with the loads: finished ones, under `mutex`.
    std::mutex mutex;
    std::vector<Done> done;
    /// Set when the registry goes: loads not started yet then do nothing.
    std::atomic<bool> stopping = false;

    Impl() = default;
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
    ~Impl() {
        stopping = true;
        wait_all(); // nothing a load uses may go before it has finished
    }

    void wait_all() {
        for (const JobHandle& load : in_flight) {
            job_system->wait(load);
        }
        in_flight.clear();
    }

    [[nodiscard]] std::string display(const fs::path& path) const {
        const fs::path relative = path.lexically_relative(root);
        return relative.empty() ? path.generic_string() : relative.generic_string();
    }

    void issue(Error error) {
        PLATO_LOG_WARN("Assets: {}", error.message);
        issues.push_back(std::move(error));
    }

    /// Adds a file to the index. Returns its asset, or nothing (an issue says why).
    std::optional<AssetId> index_file(const fs::path& path) {
        auto text = files::read_text(path);
        if (!text) {
            issue(Error{text.error().code,
                        std::format("{}: {}", display(path), text.error().message)});
            return std::nullopt;
        }
        auto header = read_header(*text);
        if (!header) {
            issue(Error{header.error().code,
                        std::format("{}: {}", display(path), header.error().message)});
            return std::nullopt;
        }
        const AssetId id(header->name);
        if (const auto found = entries.find(id); found != entries.end()) {
            const AssetInfo& first = found->second.info;
            if (first.name == header->name) {
                issue(Error{ErrorCode::AlreadyExists,
                            std::format("'{}' is in two files, {} and {}; using the first",
                                        header->name, display(first.path), display(path))});
            } else {
                issue(Error{ErrorCode::AlreadyExists,
                            std::format("the names '{}' ({}) and '{}' ({}) have the same AssetId "
                                        "hash; rename one",
                                        first.name, display(first.path), header->name,
                                        display(path))});
            }
            return std::nullopt;
        }
        entries.emplace(
            id,
            Entry{.info =
                      AssetInfo{.id = id, .name = header->name, .path = path, .type = header->type},
                  .slot = {}});
        by_path[path_key(path)] = id;
        return id;
    }

    void submit(detail::Slot& slot) {
        slot.request = next_request++;
        std::erase_if(in_flight, [](const JobHandle& load) { return load.done(); });
        in_flight.push_back(job_system->submit(
            [this, job = make_job(slot)] {
                if (stopping) {
                    return;
                }
                PLATO_PROFILE_ZONE("Load asset");
                auto data = run(job);
                const std::scoped_lock lock(mutex);
                done.push_back(Done{.request = job.request, .id = job.id, .data = std::move(data)});
            },
            JobPriority::Low));
    }

    /// Puts a finished load into its slot. Returns what happened.
    AssetEvent apply(detail::Slot& slot, Result<std::shared_ptr<const void>> result, bool log) {
        AssetEvent event{.kind = AssetEventKind::Loaded,
                         .id = slot.id,
                         .name = slot.name,
                         .version = slot.version,
                         .error = std::nullopt};
        if (result) {
            const bool reload = slot.data != nullptr;
            slot.data = std::move(*result);
            slot.error.reset();
            ++slot.version;
            event.version = slot.version;
            if (reload) {
                ++reloads;
                event.kind = AssetEventKind::Reloaded;
                if (log) {
                    PLATO_LOG_INFO("Reloaded {} (version {})", slot.name, slot.version);
                }
            } else {
                ++loads;
            }
            return event;
        }
        ++failures;
        Error error{result.error().code, std::format("{} ({}): {}", slot.name, display(slot.path),
                                                     result.error().message)};
        if (log) {
            if (slot.data != nullptr) {
                PLATO_LOG_ERROR("Could not reload {}; keeping version {}", error.message,
                                slot.version);
            } else {
                PLATO_LOG_ERROR("Could not load {}", error.message);
            }
        }
        event.kind = AssetEventKind::Failed;
        event.error = error;
        slot.error = std::move(error);
        return event;
    }

    void changed(const fs::path& path, usize& queued) {
        const auto known = by_path.find(path_key(path));
        if (known == by_path.end()) {
            if (const auto id = index_file(path)) {
                const AssetInfo& info = entries.at(*id).info;
                PLATO_LOG_INFO("New asset {} ({})", info.name, display(path));
            }
            return;
        }
        const AssetId id = known->second;
        Entry& entry = entries.at(id);
        // The header may have changed: the file can now hold another asset, or type.
        std::optional<Header> header;
        if (auto text = files::read_text(path)) {
            if (auto read = read_header(*text)) {
                header = std::move(*read);
            }
        }
        if (header && header->name != entry.info.name) {
            PLATO_LOG_WARN("Assets: {} now holds '{}', not '{}'", display(path), header->name,
                           entry.info.name);
            if (const auto slot = entry.slot.lock()) {
                slot->error = Error{ErrorCode::NotFound, std::format("{}: its file now holds '{}'",
                                                                     slot->name, header->name)};
            }
            by_path.erase(known);
            entries.erase(id);
            static_cast<void>(index_file(path));
            return;
        }
        if (header) {
            entry.info.type = header->type; // a live asset's reload then fails, saying so
        }
        if (const auto slot = entry.slot.lock()) {
            submit(*slot);
            ++queued;
        }
    }
};

// --- AssetRegistry -------------------------------------------------------------------

AssetRegistry::AssetRegistry(std::unique_ptr<Impl> impl) noexcept
    : impl_(std::move(impl)) {}
AssetRegistry::~AssetRegistry() = default;
AssetRegistry::AssetRegistry(AssetRegistry&&) noexcept = default;
AssetRegistry& AssetRegistry::operator=(AssetRegistry&&) noexcept = default;

Result<AssetRegistry> AssetRegistry::create(const AssetRegistryDesc& desc) {
    if (desc.types == nullptr || desc.jobs == nullptr) {
        return fail(ErrorCode::InvalidArgument,
                    "AssetRegistry needs a TypeRegistry and a JobSystem");
    }
    std::error_code error;
    if (!fs::is_directory(desc.root, error)) {
        return fail(ErrorCode::NotFound, "the asset folder {} does not exist", desc.root.string());
    }
    auto impl = std::make_unique<Impl>();
    impl->types = desc.types;
    impl->job_system = desc.jobs;
    impl->root = fs::absolute(desc.root, error).lexically_normal();
    impl->hot_reload = desc.hot_reload;
    impl->poll_interval = desc.poll_interval_seconds;

    std::vector<fs::path> files;
    for (auto it = fs::recursive_directory_iterator(
             impl->root, fs::directory_options::skip_permission_denied, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
        if (it->is_regular_file(error) && it->path().extension() == ".json") {
            files.push_back(it->path());
        }
    }
    std::ranges::sort(files); // the same index, and the same "first" of two, every run
    for (const fs::path& file : files) {
        static_cast<void>(impl->index_file(file));
    }
    if (impl->hot_reload) {
        impl->watcher.watch_directory(impl->root, ".json");
    }
    PLATO_LOG_INFO("Assets: {} indexed under {}{}", impl->entries.size(), impl->root.string(),
                   impl->hot_reload ? " (hot reload on)" : "");
    return AssetRegistry(std::move(impl));
}

const AssetInfo* AssetRegistry::find(AssetId id) const {
    const auto found = impl_->entries.find(id);
    return found != impl_->entries.end() ? &found->second.info : nullptr;
}

std::vector<const AssetInfo*> AssetRegistry::assets() const {
    std::vector<const AssetInfo*> all;
    all.reserve(impl_->entries.size());
    for (const auto& [id, entry] : impl_->entries) {
        all.push_back(&entry.info);
    }
    std::ranges::sort(all, {}, &AssetInfo::name);
    return all;
}

const std::vector<Error>& AssetRegistry::issues() const noexcept {
    return impl_->issues;
}

Result<std::shared_ptr<detail::Slot>> AssetRegistry::acquire(AssetId id, std::string_view name,
                                                             reflect::TypeKey type,
                                                             detail::DecodeFn decode, bool now) {
    Impl& state = *impl_;
    const auto found = state.entries.find(id);
    if (found == state.entries.end()) {
        if (!name.empty()) {
            return fail(ErrorCode::NotFound, "no asset named '{}' under {}", name,
                        state.root.string());
        }
        return fail(ErrorCode::NotFound, "no asset with the ID {} under {}", id,
                    state.root.string());
    }
    Impl::Entry& entry = found->second;
    const reflect::TypeInfo* info = state.types->find_key(type);
    if (info == nullptr) {
        return fail(ErrorCode::NotFound,
                    "{}: the C++ type asked for is not registered with reflect", entry.info.name);
    }
    if (info->name != entry.info.type) {
        return fail(ErrorCode::InvalidData, "{} is a {}, not a {}", entry.info.name,
                    entry.info.type, info->name);
    }
    auto slot = entry.slot.lock();
    if (!slot) {
        slot = std::make_shared<detail::Slot>();
        slot->id = id;
        slot->name = entry.info.name;
        slot->path = entry.info.path;
        slot->type = info;
        slot->decode = decode;
        entry.slot = slot;
    }
    if (slot->data != nullptr) {
        return slot;
    }
    if (now) {
        slot->request = 0; // a load in flight is superseded
        const AssetEvent event = state.apply(*slot, run(make_job(*slot)), false);
        if (event.error) {
            return std::unexpected(*event.error);
        }
        return slot;
    }
    if (slot->request == 0) {
        state.submit(*slot); // new, or its last load failed: (re)load
    }
    return slot;
}

long AssetRegistry::use_count(AssetId id) const {
    const auto found = impl_->entries.find(id);
    return found != impl_->entries.end() ? found->second.slot.use_count() : 0;
}

std::vector<AssetEvent> AssetRegistry::update() {
    Impl& state = *impl_;
    if (state.hot_reload && state.since_poll.elapsed_seconds() >= state.poll_interval) {
        state.since_poll.reset();
        static_cast<void>(check_files());
    }
    std::vector<Done> finished;
    {
        const std::scoped_lock lock(state.mutex);
        finished.swap(state.done);
    }
    std::vector<AssetEvent> events;
    for (Done& load : finished) {
        const auto found = state.entries.find(load.id);
        if (found == state.entries.end()) {
            continue;
        }
        const auto slot = found->second.slot.lock();
        if (!slot || slot->request != load.request) {
            continue; // nobody holds it any more, or a newer load superseded this one
        }
        slot->request = 0;
        events.push_back(state.apply(*slot, std::move(load.data), true));
    }
    return events;
}

usize AssetRegistry::check_files() {
    Impl& state = *impl_;
    usize queued = 0;
    if (!state.hot_reload) {
        return queued;
    }
    for (const fs::path& path : state.watcher.poll()) {
        state.changed(path, queued);
    }
    return queued;
}

void AssetRegistry::wait_idle() {
    impl_->wait_all();
}

std::vector<LoadedAsset> AssetRegistry::loaded() const {
    std::vector<LoadedAsset> all;
    for (const auto& [id, entry] : impl_->entries) {
        if (const auto slot = entry.slot.lock()) {
            all.push_back({.info = &entry.info,
                           .type = slot->type,
                           .data = slot->data,
                           .version = slot->version,
                           .error = slot->error});
        }
    }
    std::ranges::sort(all, {}, [](const LoadedAsset& asset) { return asset.info->name; });
    return all;
}

namespace {

/// The live slot of a loaded asset, or why there is none.
Result<std::shared_ptr<detail::Slot>> loaded_slot(const auto& entries, AssetId id) {
    const auto found = entries.find(id);
    if (found == entries.end()) {
        return fail(ErrorCode::NotFound, "no asset with the ID {}", id);
    }
    auto slot = found->second.slot.lock();
    if (!slot || slot->data == nullptr) {
        return fail(ErrorCode::NotFound, "{} is not loaded", found->second.info.name);
    }
    return slot;
}

} // namespace

Result<std::shared_ptr<void>> AssetRegistry::copy(AssetId id) const {
    auto slot = loaded_slot(impl_->entries, id);
    if (!slot) {
        return std::unexpected(std::move(slot.error()));
    }
    const detail::Slot& source = **slot;
    // Through JSON: the type-erased way to copy, and cheap next to a person editing it.
    auto text = source.type->write_json(*source.type, source.data.get(), {});
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    auto copied = source.decode(*source.type, *text);
    if (!copied) {
        return std::unexpected(std::move(copied.error()));
    }
    // Made just now, and shared with nobody: the caller may change it.
    return std::const_pointer_cast<void>(std::move(*copied));
}

Result<> AssetRegistry::replace(AssetId id, std::shared_ptr<const void> data) {
    auto slot = loaded_slot(impl_->entries, id);
    if (!slot) {
        return std::unexpected(std::move(slot.error()));
    }
    detail::Slot& target = **slot;
    if (data == nullptr) {
        return fail(ErrorCode::InvalidArgument, "{}: no data to replace it with", target.name);
    }
    if (target.type->validate != nullptr) {
        if (auto valid = target.type->validate(*target.type, data.get()); !valid) {
            return fail(valid.error().code, "{}: {}", target.name, valid.error().message);
        }
    }
    target.request = impl_->next_request++; // supersedes a load in flight
    const std::scoped_lock lock(impl_->mutex);
    impl_->done.push_back(Done{.request = target.request, .id = id, .data = std::move(data)});
    return {};
}

Result<> AssetRegistry::save(AssetId id, const void* data) const {
    auto slot = loaded_slot(impl_->entries, id);
    if (!slot) {
        return std::unexpected(std::move(slot.error()));
    }
    const detail::Slot& source = **slot;
    const void* value = data != nullptr ? data : source.data.get();
    if (source.type->validate != nullptr) {
        if (auto valid = source.type->validate(*source.type, value); !valid) {
            return fail(valid.error().code, "{}: {}", source.name, valid.error().message);
        }
    }
    auto text = source.type->write_json(*source.type, value, {{"$id", source.name}});
    if (!text) {
        return std::unexpected(std::move(text.error()));
    }
    if (auto written = files::write_text(source.path, *text); !written) {
        return fail(written.error().code, "{}: {}", source.name, written.error().message);
    }
    PLATO_LOG_INFO("Saved {} to {}", source.name, impl_->display(source.path));
    return {};
}

AssetStats AssetRegistry::stats() const {
    const Impl& state = *impl_;
    AssetStats stats{.indexed = state.entries.size(),
                     .live = 0,
                     .loading = 0,
                     .loads = state.loads,
                     .reloads = state.reloads,
                     .failures = state.failures};
    for (const auto& [id, entry] : state.entries) {
        if (const auto slot = entry.slot.lock()) {
            ++stats.live;
            stats.loading += slot->request != 0 ? 1U : 0U;
        }
    }
    return stats;
}

const fs::path& AssetRegistry::root() const noexcept {
    return impl_->root;
}

bool AssetRegistry::hot_reload() const noexcept {
    return impl_->hot_reload;
}

} // namespace plato::assets
