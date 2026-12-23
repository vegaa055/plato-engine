// Surfaces shared by name: what draws a planet and what collides with it use one Surface,
// its heightmap read once.
#pragma once

#include <plato/core/result.hpp>
#include <plato/terrain/surface.hpp>

#include <filesystem>
#include <map>
#include <memory>
#include <string>

namespace plato::terrain {

/// Keeps no surface alive: it finds the ones still in use. For one thread.
class SurfaceLibrary {
public:
    /// The surface of the definition `name` at `version` (an asset's), made if nobody has it.
    [[nodiscard]] Result<std::shared_ptr<const Surface>>
    get(const std::string& name, u32 version, const TerrainDef& def,
        const std::filesystem::path& definition_file);

private:
    struct Entry {
        u32 version = 0;
        std::weak_ptr<const Surface> surface;
    };
    std::map<std::string, Entry> entries_;
};

} // namespace plato::terrain
