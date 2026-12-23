// The cooker: source assets in, the files programs load out.
//
// Meshes: every plato.ImportedMesh definition (a glTF source and its settings,
// geometry/imported_mesh.hpp) becomes "<out>/<asset name>.pmesh" (geometry/mesh_file.hpp):
// imported, simplified if asked, flattened if asked, optimised, made in coarser levels of
// detail, each split into meshlets, and compressed.
//
// Textures: every plato.Texture definition (a picture and what is in it, texture/texture.hpp)
// becomes "<out>/<asset name>.ktx2" (texture/texture_file.hpp): halved until it fits, with
// every smaller size, and compressed.
//
// Each cooked file carries a key: a hash of everything it was made from (the settings,
// every byte of the source files, the cooker's and the file format's versions). Cooking
// again is skipped while the key still matches, so running the cooker on every build is
// cheap, and a program can tell a stale file from a current one by reading 64 bytes.
//
//   plato-cook --root assets --out build/debug/bin/cooked      (apps/cook)
//
//   // A development program: the cooked file, cooked again first if it is stale.
//   auto mesh = cook::load_or_cook(def, info.path, cook::cooked_path(dir, info.name));
#pragma once

#include <plato/cook/gltf_import.hpp>
#include <plato/core/result.hpp>
#include <plato/geometry/imported_mesh.hpp>
#include <plato/geometry/mesh_file.hpp>
#include <plato/geometry/mesh_optimize.hpp>
#include <plato/texture/texture_file.hpp>

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace plato::assets {
class AssetRegistry;
}

namespace plato::cook {

/// Raise when the cooker makes different output from the same input, so every cooked
/// file is made again.
inline constexpr u32 cooker_version = 2;

/// The cooked file of asset `asset_name`: "<cooked_dir>/<asset_name>.pmesh".
[[nodiscard]] std::filesystem::path cooked_path(const std::filesystem::path& cooked_dir,
                                                std::string_view asset_name);

/// The same for a texture: "<cooked_dir>/<asset_name>.ktx2".
[[nodiscard]] std::filesystem::path cooked_texture_path(const std::filesystem::path& cooked_dir,
                                                        std::string_view asset_name);

/// The source file `def` names, from the definition file's folder.
[[nodiscard]] std::filesystem::path source_path(const geometry::ImportedMeshDef& def,
                                                const std::filesystem::path& definition_file);
[[nodiscard]] std::filesystem::path source_path(const texture::TextureDef& def,
                                                const std::filesystem::path& definition_file);

/// The key of what `def` makes: its settings and every byte of its source files.
[[nodiscard]] Result<u64> cook_key(const geometry::ImportedMeshDef& def,
                                   const std::filesystem::path& definition_file);
[[nodiscard]] Result<u64> cook_key(const texture::TextureDef& def,
                                   const std::filesystem::path& definition_file);

struct CookedMesh {
    geometry::MeshData mesh; ///< with the triangles of every level
    geometry::MeshDetail detail;
    geometry::Rig rig;
    u64 key = 0;
    ImportStats import;
    geometry::SimplifyStats simplify;
    geometry::OptimizeStats optimize;
};

/// Import, then simplify, flatten and optimise as `def` says, and make its levels of detail.
/// Writes nothing.
[[nodiscard]] Result<CookedMesh> cook_mesh(const geometry::ImportedMeshDef& def,
                                           const std::filesystem::path& definition_file);

struct CookedTexture {
    std::vector<std::byte> file; ///< the .ktx2 file
    u64 key = 0;
    u32 width = 0;
    u32 height = 0;
    u32 levels = 0;
};

/// Read the picture, make its smaller sizes and compress them. Writes nothing.
[[nodiscard]] Result<CookedTexture> cook_texture(const texture::TextureDef& def,
                                                 const std::filesystem::path& definition_file);

enum class CookStatus : u8 {
    UpToDate, ///< the cooked file's key matched: nothing done
    Cooked,   ///< made (again) and written
    Stale,    ///< out of date, and not cooked (check only)
    Failed,
};
[[nodiscard]] std::string_view to_string(CookStatus status) noexcept;

/// Whether `cooked_file` is current for `def`: its header's key against cook_key().
/// Missing or unreadable files are stale.
[[nodiscard]] Result<bool> is_up_to_date(const geometry::ImportedMeshDef& def,
                                         const std::filesystem::path& definition_file,
                                         const std::filesystem::path& cooked_file);
[[nodiscard]] Result<bool> is_up_to_date(const texture::TextureDef& def,
                                         const std::filesystem::path& definition_file,
                                         const std::filesystem::path& cooked_file);

struct LoadedMesh {
    geometry::MeshFile file;
    bool cooked = false; ///< it was stale, so cooked and written just now
};

/// The cooked mesh, cooked and written first if missing or stale.
[[nodiscard]] Result<LoadedMesh> load_or_cook(const geometry::ImportedMeshDef& def,
                                              const std::filesystem::path& definition_file,
                                              const std::filesystem::path& cooked_file);

struct LoadedTexture {
    texture::TextureData texture;
    bool cooked = false; ///< it was stale, so cooked and written just now
};

/// The cooked texture as `support` can use it, cooked and written first if missing or stale.
/// Different ones may be loaded by several threads at once.
[[nodiscard]] Result<LoadedTexture> load_or_cook(const texture::TextureDef& def,
                                                 const std::filesystem::path& definition_file,
                                                 const std::filesystem::path& cooked_file,
                                                 const texture::TextureSupport& support);

struct CookOptions {
    std::filesystem::path out; ///< the cooked folder
    bool force = false;        ///< cook even what is up to date
    bool check_only = false;   ///< report what is stale; write nothing
};

struct CookReport {
    std::string name; ///< the asset's
    CookStatus status = CookStatus::Failed;
    std::optional<Error> error;
    std::optional<CookedMesh> cooked; ///< when cooked (the mesh, its stats)
    std::optional<CookedTexture> cooked_texture;
    usize file_bytes = 0; ///< the cooked file's size
    f64 seconds = 0.0;
};

/// Cooks every plato.ImportedMesh and plato.Texture the registry indexes (sorted by name).
/// Each one stands alone: one failing does not stop the others. One after another, as a
/// texture is compressed on every processor thread already.
[[nodiscard]] std::vector<CookReport> cook_assets(assets::AssetRegistry& registry,
                                                  const CookOptions& options);

} // namespace plato::cook
