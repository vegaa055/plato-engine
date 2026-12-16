// AssetHandle<T>: a counted reference to a loaded definition.
//
// Handles are cheap to copy. Every handle to an asset shares one slot, and the asset is
// unloaded when the last handle goes. The registry itself holds no reference, so
// nothing stays loaded that nobody uses.
//
// A handle always shows the asset's current version. A hot reload replaces the data in
// place, between frames, in AssetRegistry::update(): every handle sees the new data at
// once, and version() goes up by one. So:
//   - keep the handle, not a reference to the data, across frames;
//   - code that copies values out of a definition (into components, say) compares
//     version() with the version it copied, and copies again when it changes;
//   - pin() keeps one version alive regardless (for work that outlives a frame).
//
// A reload that fails (a typo while editing) keeps the previous data: ready() stays
// true and error() says what went wrong, until a later reload succeeds.
//
// Handles are read on any thread, but only between calls to AssetRegistry::update(),
// which is the only thing that changes them.
#pragma once

#include <plato/core/assert.hpp>
#include <plato/core/id.hpp>
#include <plato/core/result.hpp>
#include <plato/reflect/type_info.hpp>

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace plato::assets {

enum class AssetState : u8 {
    Loading, ///< not loaded yet
    Ready,   ///< data available (perhaps an older version, if a reload failed)
    Failed,  ///< the load failed and there is no data; error() says why
};

class AssetRegistry;

namespace detail {

/// Reads a file's text into a new object of `type` (loads and reloads alike).
using DecodeFn = Result<std::shared_ptr<const void>> (*)(const reflect::TypeInfo& type,
                                                         std::string_view text);

template <class T>
Result<std::shared_ptr<const void>> decode(const reflect::TypeInfo& type, std::string_view text) {
    auto value = std::make_shared<T>();
    if (auto read = type.read_json(type, value.get(), text); !read) {
        return std::unexpected(std::move(read.error()));
    }
    return std::shared_ptr<const void>(std::move(value));
}

/// One asset in memory, shared by its handles. Changed only by AssetRegistry::update()
/// and the loading calls, on the thread that owns the registry.
struct Slot {
    AssetId id;
    std::string name; ///< "sandbox.ship"
    std::filesystem::path path;
    const reflect::TypeInfo* type = nullptr;
    DecodeFn decode = nullptr;
    std::shared_ptr<const void> data;
    std::optional<Error> error; ///< of the latest load or reload, if it failed
    u32 version = 0;            ///< 1 after the first load, +1 per reload
    u64 request = 0;            ///< the load in flight, 0 if none
};

} // namespace detail

template <class T>
class AssetHandle {
public:
    AssetHandle() = default;

    /// Refers to an asset (whatever its state). A default handle refers to none.
    [[nodiscard]] bool valid() const noexcept { return slot_ != nullptr; }
    [[nodiscard]] bool ready() const noexcept { return slot_ && slot_->data != nullptr; }
    [[nodiscard]] AssetState state() const noexcept {
        if (ready()) {
            return AssetState::Ready;
        }
        return slot_ && slot_->error ? AssetState::Failed : AssetState::Loading;
    }

    /// The data, or null unless ready().
    [[nodiscard]] const T* get() const noexcept {
        return slot_ ? static_cast<const T*>(slot_->data.get()) : nullptr;
    }
    [[nodiscard]] const T& operator*() const {
        PLATO_ASSERT(ready(), "asset is not loaded");
        return *get();
    }
    [[nodiscard]] const T* operator->() const {
        PLATO_ASSERT(ready(), "asset is not loaded");
        return get();
    }
    /// The current version's data, kept alive by the pointer even after reloads.
    [[nodiscard]] std::shared_ptr<const T> pin() const {
        return slot_ ? std::static_pointer_cast<const T>(slot_->data) : nullptr;
    }

    [[nodiscard]] AssetId id() const noexcept { return slot_ ? slot_->id : AssetId{}; }
    [[nodiscard]] std::string_view name() const noexcept {
        return slot_ ? std::string_view(slot_->name) : std::string_view{};
    }
    /// 0 until loaded; 1 after the first load; +1 with each successful reload.
    [[nodiscard]] u32 version() const noexcept { return slot_ ? slot_->version : 0; }
    /// Why the latest load or reload failed, or null if it did not.
    [[nodiscard]] const Error* error() const noexcept {
        const detail::Slot* slot = slot_.get();
        if (slot == nullptr || !slot->error.has_value()) {
            return nullptr;
        }
        return std::addressof(*slot->error);
    }
    /// How many handles share this asset, this one included.
    [[nodiscard]] long use_count() const noexcept { return slot_.use_count(); }

    friend bool operator==(const AssetHandle& a, const AssetHandle& b) noexcept {
        return a.slot_ == b.slot_;
    }

private:
    friend class AssetRegistry;
    explicit AssetHandle(std::shared_ptr<detail::Slot> slot) noexcept
        : slot_(std::move(slot)) {}

    std::shared_ptr<detail::Slot> slot_;
};

} // namespace plato::assets
