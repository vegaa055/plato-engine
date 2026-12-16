// The asset registry: finds definition files, loads them in the background, shares
// them through counted handles, and reloads them when they change on disk.
//
// A definition file names its type and its asset ID in its header:
//
//   assets/sandbox/ship.def.json
//   {
//     "$type": "sandbox.ShipDef@1",
//     "$id": "sandbox.ship",
//     "mass": 1000
//   }
//
// Code asks for assets by ID, never by path, so files can move freely:
//
//   assets::AssetRegistry registry = assets::AssetRegistry::create(
//       {.types = &types, .jobs = &jobs, .root = assets_dir, .hot_reload = true}).value();
//   auto ship = registry.load<ShipDef>("sandbox.ship"_id);     // Loading
//   ...each frame, on the main thread:
//   registry.update();                                         // Ready, reloads applied
//
// create() indexes every *.json file under the root by reading its header only.
// Problems (a file without "$id", two files with one ID) are logged and kept in
// issues(); the other assets stay usable.
//
// Loads run as low-priority jobs on the job system (core/jobs.hpp); update() publishes
// their results, so handles change only there. load_now() loads on the calling thread
// instead, for start-up and tools. The registry and the handles it makes belong to the
// thread that made the job system (the main one); handles may be read elsewhere between
// updates, by systems running in parallel among them. The TypeRegistry and the
// JobSystem must outlive the registry, whose destruction waits for its loads.
#pragma once

#include <plato/assets/asset_handle.hpp>
#include <plato/core/id.hpp>
#include <plato/core/jobs.hpp>
#include <plato/core/result.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace plato::reflect {
class TypeRegistry;
}

namespace plato::assets {

struct AssetRegistryDesc {
    const reflect::TypeRegistry* types = nullptr;
    JobSystem* jobs = nullptr;  ///< runs the background loads
    std::filesystem::path root; ///< searched recursively for *.json definitions
    bool hot_reload = false;    ///< watch the root; reload assets whose files change
    f64 poll_interval_seconds = 0.25;
};

/// What the index knows about an asset, loaded or not.
struct AssetInfo {
    AssetId id;
    std::string name;           ///< "sandbox.ship"
    std::filesystem::path path; ///< absolute
    std::string type;           ///< "sandbox.ShipDef" (from "$type", without the version)
};

enum class AssetEventKind : u8 {
    Loaded,   ///< first data
    Reloaded, ///< new data replaced the old
    Failed,   ///< a load or reload failed (a failed reload keeps the old data)
};

struct AssetEvent {
    AssetEventKind kind = AssetEventKind::Loaded;
    AssetId id;
    std::string name;
    u32 version = 0;
    std::optional<Error> error;
};

/// A loaded asset, untyped: what an editor needs to show and change it.
struct LoadedAsset {
    const AssetInfo* info = nullptr;
    const reflect::TypeInfo* type = nullptr;
    std::shared_ptr<const void> data; ///< the current version (null while loading)
    u32 version = 0;
    std::optional<Error> error; ///< of the latest load or reload, if it failed
};

struct AssetStats {
    usize indexed = 0; ///< files in the index
    usize live = 0;    ///< assets that have handles
    usize loading = 0; ///< loads in flight
    u64 loads = 0;     ///< finished first loads
    u64 reloads = 0;
    u64 failures = 0;
};

/// "sandbox.ship": letters, digits, '_' and '-', in dot-separated parts.
[[nodiscard]] bool valid_asset_name(std::string_view name) noexcept;

/// Where an app finds its assets. A development build writes the source tree's
/// assets/ folder to <bin>/assets.source; with `prefer_sources` (hot reload), that
/// folder is used, so edits are seen without a rebuild. Otherwise, <bin>/assets.
[[nodiscard]] std::filesystem::path find_asset_root(const std::filesystem::path& executable_dir,
                                                    bool prefer_sources);

class AssetRegistry {
public:
    /// Fails if `types` is null or the root is not a directory.
    [[nodiscard]] static Result<AssetRegistry> create(const AssetRegistryDesc& desc);

    ~AssetRegistry();
    AssetRegistry(AssetRegistry&&) noexcept;
    AssetRegistry& operator=(AssetRegistry&&) noexcept;
    AssetRegistry(const AssetRegistry&) = delete;
    AssetRegistry& operator=(const AssetRegistry&) = delete;

    // --- The index ---------------------------------------------------------------------

    [[nodiscard]] const AssetInfo* find(AssetId id) const;
    /// Every indexed asset, by name.
    [[nodiscard]] std::vector<const AssetInfo*> assets() const;
    /// Problems found while indexing (at creation and since, with hot reload).
    [[nodiscard]] const std::vector<Error>& issues() const noexcept;

    // --- Loading -----------------------------------------------------------------------

    /// A handle to the asset, loading it in the background if nobody holds it yet (or
    /// its last load failed). Fails at once for an unknown ID, an unregistered T, or a
    /// file whose "$type" is not T's.
    template <class T>
    [[nodiscard]] Result<AssetHandle<T>> load(AssetId id) {
        return make_handle<T>(acquire(id, {}, reflect::type_key<T>(), &detail::decode<T>, false));
    }
    /// By name: the same, with the name in any error.
    template <class T>
    [[nodiscard]] Result<AssetHandle<T>> load(std::string_view name) {
        return make_handle<T>(
            acquire(AssetId(name), name, reflect::type_key<T>(), &detail::decode<T>, false));
    }

    /// As load(), but on this thread: when it returns, the handle is ready, or this
    /// fails with the reason.
    template <class T>
    [[nodiscard]] Result<AssetHandle<T>> load_now(AssetId id) {
        return make_handle<T>(acquire(id, {}, reflect::type_key<T>(), &detail::decode<T>, true));
    }
    template <class T>
    [[nodiscard]] Result<AssetHandle<T>> load_now(std::string_view name) {
        return make_handle<T>(
            acquire(AssetId(name), name, reflect::type_key<T>(), &detail::decode<T>, true));
    }

    /// How many handles share the asset (0 if it is not loaded).
    [[nodiscard]] long use_count(AssetId id) const;

    // --- Running -----------------------------------------------------------------------

    /// Once per frame: publishes finished loads and reloads, and with hot reload checks
    /// the files (every poll_interval_seconds). Returns what happened.
    std::vector<AssetEvent> update();
    /// Checks the files now, queueing reloads for those that changed and settled (see
    /// FileWatcher: a change is seen on one check and acted on at the next). Returns the
    /// number of reloads queued. update() calls this itself with hot reload on.
    usize check_files();
    /// Blocks until no load is in flight. Call update() afterwards to publish them.
    void wait_idle();

    // --- Editing (the inspector) -------------------------------------------------------
    //
    // An editor changes a copy, never the shared data: copy(), edit it, then replace()
    // to publish it to every handle like a reload, and save() to write it to the file.

    /// Every asset somebody holds, by name.
    [[nodiscard]] std::vector<LoadedAsset> loaded() const;
    /// A new, private copy of the asset's current data, for an editor to change. Fails
    /// unless the asset is loaded.
    [[nodiscard]] Result<std::shared_ptr<void>> copy(AssetId id) const;
    /// Publishes `data` (of the asset's type) as the asset's next version at the next
    /// update(), as a reload would, superseding any load in flight. Fails, changing
    /// nothing, unless the asset is loaded and the data passes the type's validate().
    Result<> replace(AssetId id, std::shared_ptr<const void> data);
    /// Writes `data` (of the asset's type), or else the asset's current data, to its file:
    /// pretty JSON, with its "$type" at the current version and its "$id". Fails if the
    /// asset is not loaded or the data does not pass validate(). With hot reload on, the
    /// registry then sees the change and reloads what was written.
    Result<> save(AssetId id, const void* data = nullptr) const;

    [[nodiscard]] AssetStats stats() const;
    [[nodiscard]] const std::filesystem::path& root() const noexcept;
    [[nodiscard]] bool hot_reload() const noexcept;

private:
    struct Impl;
    explicit AssetRegistry(std::unique_ptr<Impl> impl) noexcept;

    Result<std::shared_ptr<detail::Slot>> acquire(AssetId id, std::string_view name,
                                                  reflect::TypeKey type, detail::DecodeFn decode,
                                                  bool now);

    template <class T>
    static Result<AssetHandle<T>> make_handle(Result<std::shared_ptr<detail::Slot>> slot) {
        if (!slot) {
            return std::unexpected(std::move(slot.error()));
        }
        return AssetHandle<T>(std::move(*slot));
    }

    std::unique_ptr<Impl> impl_;
};

} // namespace plato::assets
