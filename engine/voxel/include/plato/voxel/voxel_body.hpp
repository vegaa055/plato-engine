// Voxel bodies as data: a definition that says what a voxel asteroid is made of and how
// it is shaped, so it lives in an asset file, hot-reloads and is tuned in the inspector.
//
//   assets/sandbox/voxels/asteroid.voxels.json
//   {
//     "$type": "plato.VoxelBody@1",
//     "$id": "sandbox.voxels.asteroid",
//     "voxel_size": 0.25,
//     "radius": 9,
//     "types": [ { "name": "regolith", "color": [0.5, 0.46, 0.42] },
//                { "name": "rock",     "color": [0.33, 0.31, 0.3] },
//                { "name": "ice",      "color": [0.6, 0.8, 0.95] } ],
//     "surface": "regolith", "interior": "rock", "vein": "ice"
//   }
//
//   auto volume = voxel::generate_volume(def, &jobs);   // Result<VoxelVolume>
//
// The shape: a sphere of `radius` metres whose surface is pushed in and out by fBm
// noise (`roughness` x radius at most). Voxels within `crust_depth` metres of the
// surface are `surface`; deeper ones are `interior`, except where a second noise field
// is near zero (within `vein_width`): there, `vein`, in thin winding sheets.
//
// VoxelIds: a type's id is its place in `types` plus 1 (0 is empty). Reordering the
// types changes what saved voxel data means.
#pragma once

#include <plato/core/result.hpp>
#include <plato/voxel/chunk.hpp>

#include <string>
#include <string_view>
#include <vector>

namespace plato::reflect {
class TypeRegistry;
}

namespace plato::voxel {

/// plato.VoxelType: one kind of voxel.
struct VoxelType {
    std::string name;
    vec3 color{0.5F}; ///< linear RGB
    /// J/m^3: what it takes to break a cubic metre of it loose. Impacts carve craters by
    /// it (the sandbox's damage system): regolith is weak, solid rock and ice far less so.
    f64 strength = 1e5;
};

/// plato.VoxelBody@1.
struct VoxelBodyDef {
    f64 voxel_size = 0.25; ///< metres
    f64 radius = 8.0;      ///< metres, before the noise
    u32 seed = 1;
    f64 frequency = 0.15; ///< of the surface noise, per metre
    u32 octaves = 4;
    f64 roughness = 0.3;    ///< how far the noise moves the surface, as a share of radius
    f64 crust_depth = 0.75; ///< metres
    std::vector<VoxelType> types = {};
    std::string surface; ///< type names
    std::string interior;
    std::string vein;          ///< empty: no veins
    f64 vein_frequency = 0.35; ///< per metre
    f64 vein_width = 0.06;     ///< of the vein noise, either side of 0

    /// Sizes positive, at most 4096 voxels across, 1-12 octaves, 1-1000 unique type
    /// names with positive strengths, and the named types among them.
    [[nodiscard]] Result<> validate() const;
    /// The id of the type named `name`, or empty_voxel.
    [[nodiscard]] VoxelId id_of(std::string_view name) const noexcept;
    /// Colours by id (index 0, empty, is black): what the mesher takes.
    [[nodiscard]] std::vector<vec3> colors() const;
};

/// Registers plato.VoxelType and plato.VoxelBody with reflect.
Result<> register_types(reflect::TypeRegistry& types);

} // namespace plato::voxel
