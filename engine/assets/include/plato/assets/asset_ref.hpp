// AssetRef<T>: a reference to an asset from inside data.
//
// A component or a definition names another asset by its "$id"; files store just the
// name:
//
//   struct ShipTuning { assets::AssetRef<ShipDef> def; };
//   "sandbox.ShipTuning": { "def": "sandbox.ship" }
//
// The handle is found at run time: resolve() asks the registry (once), and the data is
// there when ready(); resolve_now() waits for it (or fails), for loading a scene. take_update()
// tells code that copies values out of the asset when to copy them again: once after the first
// load, and once after each reload.
#pragma once

#include <plato/assets/asset_registry.hpp>

#include <string>

#include <glaze/core/common.hpp>

namespace plato::assets {

template <class T>
struct AssetRef {
    std::string name;      ///< the asset's "$id": all that is saved
    AssetHandle<T> handle; ///< found by resolve(); not saved
    u32 seen = 0;          ///< the version take_update() last reported; not saved

    /// Asks the registry for the asset, unless that was done already. Fails for an
    /// unknown name or an asset of another type.
    Result<> resolve(AssetRegistry& registry) {
        if (handle.valid()) {
            return {};
        }
        auto loaded = registry.load<T>(name);
        if (!loaded) {
            return std::unexpected(std::move(loaded.error()));
        }
        handle = std::move(*loaded);
        return {};
    }
    /// As resolve(), but loads on this thread: when it returns, ready() is true, or this
    /// fails with the reason.
    Result<> resolve_now(AssetRegistry& registry) {
        if (handle.ready()) {
            return {};
        }
        auto loaded = registry.load_now<T>(name);
        if (!loaded) {
            return std::unexpected(std::move(loaded.error()));
        }
        handle = std::move(*loaded);
        return {};
    }

    [[nodiscard]] bool ready() const noexcept { return handle.ready(); }
    [[nodiscard]] const T* get() const noexcept { return handle.get(); }
    [[nodiscard]] const T& operator*() const { return *handle; }
    [[nodiscard]] const T* operator->() const { return handle.operator->(); }

    /// True once for each new version of the data: its first load, then each reload.
    [[nodiscard]] bool take_update() noexcept {
        if (!handle.ready() || handle.version() == seen) {
            return false;
        }
        seen = handle.version();
        return true;
    }

    /// References are equal when they name the same asset.
    friend bool operator==(const AssetRef& a, const AssetRef& b) noexcept {
        return a.name == b.name;
    }
};

} // namespace plato::assets

/// Read and written as the name alone: "sandbox.ship".
template <class T>
struct glz::meta<plato::assets::AssetRef<T>> {
    static constexpr auto value = &plato::assets::AssetRef<T>::name;
};
