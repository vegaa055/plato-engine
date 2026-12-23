#include <plato/terrain/surface_library.hpp>

#include <utility>

namespace plato::terrain {

Result<std::shared_ptr<const Surface>>
SurfaceLibrary::get(const std::string& name, u32 version, const TerrainDef& def,
                    const std::filesystem::path& definition_file) {
    if (const auto found = entries_.find(name);
        found != entries_.end() && found->second.version == version) {
        if (auto surface = found->second.surface.lock()) {
            return surface;
        }
    }
    auto made = load_surface(def, definition_file);
    if (made) {
        entries_[name] = {.version = version, .surface = *made};
    }
    return made;
}

} // namespace plato::terrain
