#include <plato/assets/asset_registry.hpp>
#include <plato/cook/cook.hpp>
#include <plato/core/file.hpp>
#include <plato/core/profile.hpp>
#include <plato/core/time.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <span>

namespace plato::cook {
namespace {

/// FNV-1a, 64 bits, fed piece by piece.
class Hasher {
public:
    void bytes(std::span<const std::byte> data) noexcept {
        for (const std::byte b : data) {
            hash_ ^= static_cast<u64>(b);
            hash_ *= 0x100000001b3ULL;
        }
    }
    template <class T>
        requires std::is_trivially_copyable_v<T>
    void value(const T& v) noexcept {
        bytes(std::as_bytes(std::span(&v, 1)));
    }
    void text(std::string_view s) noexcept {
        value(u64{s.size()});
        bytes(std::as_bytes(std::span(s.data(), s.size())));
    }
    [[nodiscard]] u64 result() const noexcept { return hash_; }

private:
    u64 hash_ = 0xcbf29ce484222325ULL;
};

/// Every setting of the definition: add a field to ImportedMeshDef, add it here.
void hash_settings(Hasher& hasher, const geometry::ImportedMeshDef& def) {
    hasher.text(def.source);
    hasher.text(def.mesh);
    hasher.value(def.scale);
    hasher.text(def.up);
    hasher.value(def.center);
    hasher.value(def.flat);
    hasher.value(def.color);
    hasher.value(def.optimize);
    hasher.value(def.simplify);
    hasher.value(def.simplify_error);
}

} // namespace

std::filesystem::path cooked_path(const std::filesystem::path& cooked_dir,
                                  std::string_view asset_name) {
    return cooked_dir / (std::string(asset_name) + ".pmesh");
}

std::filesystem::path source_path(const geometry::ImportedMeshDef& def,
                                  const std::filesystem::path& definition_file) {
    return (definition_file.parent_path() / def.source).lexically_normal();
}

Result<u64> cook_key(const geometry::ImportedMeshDef& def,
                     const std::filesystem::path& definition_file) {
    PLATO_PROFILE_ZONE("cook::cook_key");
    if (auto valid = def.validate(); !valid) {
        return std::unexpected(std::move(valid.error()));
    }
    auto files = source_files(source_path(def, definition_file));
    if (!files) {
        return std::unexpected(std::move(files.error()));
    }
    Hasher hasher;
    hasher.value(cooker_version);
    hasher.value(geometry::mesh_file_version);
    hash_settings(hasher, def);
    for (const std::filesystem::path& file : *files) {
        auto bytes = files::read_bytes(file);
        if (!bytes) {
            return std::unexpected(std::move(bytes.error()));
        }
        hasher.value(u64{bytes->size()});
        hasher.bytes(*bytes);
    }
    return hasher.result();
}

Result<CookedMesh> cook_mesh(const geometry::ImportedMeshDef& def,
                             const std::filesystem::path& definition_file) {
    PLATO_PROFILE_ZONE("cook::cook_mesh");
    auto key = cook_key(def, definition_file);
    if (!key) {
        return std::unexpected(std::move(key.error()));
    }
    CookedMesh cooked;
    cooked.key = *key;
    auto mesh = import_gltf(source_path(def, definition_file), def, &cooked.import);
    if (!mesh) {
        return std::unexpected(std::move(mesh.error()));
    }
    cooked.mesh = std::move(*mesh);
    // Simplify while vertices are still shared (flat triangles share none, so would not
    // simplify), then facet, then order for the GPU.
    cooked.simplify = geometry::simplify(cooked.mesh, def.simplify, def.simplify_error);
    if (def.flat) {
        geometry::flatten(cooked.mesh);
    }
    if (def.optimize) {
        cooked.optimize = geometry::optimize(cooked.mesh);
    } else {
        cooked.optimize.vertices_before = cooked.optimize.vertices_after =
            cooked.mesh.vertices.size();
        cooked.optimize.acmr_before = cooked.optimize.acmr_after =
            geometry::average_cache_miss_ratio(cooked.mesh);
    }
    return cooked;
}

std::string_view to_string(CookStatus status) noexcept {
    switch (status) {
    case CookStatus::UpToDate: return "up to date";
    case CookStatus::Cooked: return "cooked";
    case CookStatus::Stale: return "stale";
    case CookStatus::Failed: return "failed";
    }
    return "?";
}

Result<bool> is_up_to_date(const geometry::ImportedMeshDef& def,
                           const std::filesystem::path& definition_file,
                           const std::filesystem::path& cooked_file) {
    auto key = cook_key(def, definition_file);
    if (!key) {
        return std::unexpected(std::move(key.error()));
    }
    auto bytes = files::read_bytes(cooked_file);
    if (!bytes) {
        return false;
    }
    auto info = geometry::read_mesh_file_info(*bytes);
    return info && info->key == *key;
}

Result<LoadedMesh> load_or_cook(const geometry::ImportedMeshDef& def,
                                const std::filesystem::path& definition_file,
                                const std::filesystem::path& cooked_file) {
    auto key = cook_key(def, definition_file);
    if (!key) {
        return std::unexpected(std::move(key.error()));
    }
    if (auto existing = geometry::read_mesh_file(cooked_file);
        existing && existing->info.key == *key) {
        return LoadedMesh{.file = std::move(*existing), .cooked = false};
    }
    auto cooked = cook_mesh(def, definition_file);
    if (!cooked) {
        return std::unexpected(std::move(cooked.error()));
    }
    if (auto written = geometry::write_mesh_file(cooked_file, cooked->mesh, cooked->key);
        !written) {
        return std::unexpected(std::move(written.error()));
    }
    // Read back what was written: the same bytes a later run loads.
    auto file = geometry::read_mesh_file(cooked_file);
    if (!file) {
        return std::unexpected(std::move(file.error()));
    }
    return LoadedMesh{.file = std::move(*file), .cooked = true};
}

std::vector<CookReport> cook_assets(assets::AssetRegistry& registry, const CookOptions& options) {
    PLATO_PROFILE_ZONE("cook::cook_assets");
    std::vector<CookReport> reports;
    for (const assets::AssetInfo* info : registry.assets()) {
        if (info->type != "plato.ImportedMesh") {
            continue;
        }
        CookReport& report = reports.emplace_back();
        report.name = info->name;
        const Stopwatch timer;
        const auto failed = [&](Error error) {
            report.status = CookStatus::Failed;
            report.error = std::move(error);
            report.seconds = timer.elapsed_seconds();
        };
        auto def = registry.load_now<geometry::ImportedMeshDef>(info->id);
        if (!def) {
            failed(std::move(def.error()));
            continue;
        }
        const std::filesystem::path target = cooked_path(options.out, info->name);
        if (!options.force) {
            auto current = is_up_to_date(**def, info->path, target);
            if (!current) {
                failed(std::move(current.error()));
                continue;
            }
            if (*current) {
                report.status = CookStatus::UpToDate;
                std::error_code error;
                report.file_bytes = std::filesystem::file_size(target, error);
                report.seconds = timer.elapsed_seconds();
                continue;
            }
        }
        if (options.check_only) {
            report.status = CookStatus::Stale;
            report.seconds = timer.elapsed_seconds();
            continue;
        }
        auto cooked = cook_mesh(**def, info->path);
        if (!cooked) {
            failed(std::move(cooked.error()));
            continue;
        }
        if (auto written = geometry::write_mesh_file(target, cooked->mesh, cooked->key); !written) {
            failed(std::move(written.error()));
            continue;
        }
        std::error_code error;
        report.file_bytes = std::filesystem::file_size(target, error);
        report.status = CookStatus::Cooked;
        report.cooked = std::move(*cooked);
        report.seconds = timer.elapsed_seconds();
    }
    return reports;
}

} // namespace plato::cook
