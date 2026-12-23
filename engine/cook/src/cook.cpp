#include <plato/assets/asset_registry.hpp>
#include <plato/cook/cook.hpp>
#include <plato/cook/picture.hpp>
#include <plato/core/file.hpp>
#include <plato/core/profile.hpp>
#include <plato/core/time.hpp>

#include <algorithm>
#include <bit>
#include <cstring>
#include <span>
#include <system_error>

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
    hasher.value(def.levels);
    hasher.value(def.animated);
}

/// Every setting of TextureDef, likewise.
void hash_settings(Hasher& hasher, const texture::TextureDef& def) {
    hasher.text(def.source);
    hasher.text(def.content);
    hasher.value(def.max_size);
    hasher.value(def.effort);
}

Result<> write_file(const std::filesystem::path& path, std::span<const std::byte> bytes) {
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
        return fail(ErrorCode::IoError, "cannot make {}: {}", path.parent_path().string(),
                    error.message());
    }
    return files::write_bytes(path, bytes);
}

} // namespace

std::filesystem::path cooked_path(const std::filesystem::path& cooked_dir,
                                  std::string_view asset_name) {
    return cooked_dir / (std::string(asset_name) + ".pmesh");
}

std::filesystem::path cooked_texture_path(const std::filesystem::path& cooked_dir,
                                          std::string_view asset_name) {
    return cooked_dir / (std::string(asset_name) + ".ktx2");
}

std::filesystem::path source_path(const texture::TextureDef& def,
                                  const std::filesystem::path& definition_file) {
    return (definition_file.parent_path() / def.source).lexically_normal();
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

Result<u64> cook_key(const texture::TextureDef& def, const std::filesystem::path& definition_file) {
    PLATO_PROFILE_ZONE("cook::cook_key");
    if (auto valid = def.validate(); !valid) {
        return std::unexpected(std::move(valid.error()));
    }
    auto bytes = files::read_bytes(source_path(def, definition_file));
    if (!bytes) {
        return std::unexpected(std::move(bytes.error()));
    }
    Hasher hasher;
    hasher.value(cooker_version);
    hash_settings(hasher, def);
    hasher.value(u64{bytes->size()});
    hasher.bytes(*bytes);
    return hasher.result();
}

Result<CookedTexture> cook_texture(const texture::TextureDef& def,
                                   const std::filesystem::path& definition_file) {
    PLATO_PROFILE_ZONE("cook::cook_texture");
    const auto key = cook_key(def, definition_file);
    if (!key) {
        return std::unexpected(key.error());
    }
    const auto content = texture::parse_content(def.content);
    if (!content) {
        return std::unexpected(content.error());
    }
    auto picture = read_picture(source_path(def, definition_file));
    if (!picture) {
        return std::unexpected(std::move(picture.error()));
    }
    const std::vector<Picture> mips = mip_chain(std::move(*picture), *content, def.max_size);
    auto file = encode_texture(mips, *content, def.effort, *key);
    if (!file) {
        return std::unexpected(std::move(file.error()));
    }
    return CookedTexture{.file = std::move(*file),
                         .key = *key,
                         .width = mips.front().width,
                         .height = mips.front().height,
                         .levels = static_cast<u32>(mips.size())};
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
    auto mesh = import_gltf(source_path(def, definition_file), def, &cooked.import, &cooked.rig);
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
    cooked.detail = geometry::build_detail(cooked.mesh, def.levels);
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

Result<bool> is_up_to_date(const texture::TextureDef& def,
                           const std::filesystem::path& definition_file,
                           const std::filesystem::path& cooked_file) {
    const auto key = cook_key(def, definition_file);
    if (!key) {
        return std::unexpected(key.error());
    }
    const auto bytes = files::read_bytes(cooked_file);
    if (!bytes) {
        return false;
    }
    const auto info = texture::read_texture_file_info(*bytes);
    return info && info->key == *key;
}

Result<LoadedTexture> load_or_cook(const texture::TextureDef& def,
                                   const std::filesystem::path& definition_file,
                                   const std::filesystem::path& cooked_file,
                                   const texture::TextureSupport& support) {
    const auto key = cook_key(def, definition_file);
    if (!key) {
        return std::unexpected(key.error());
    }
    if (const auto bytes = files::read_bytes(cooked_file)) {
        const auto info = texture::read_texture_file_info(*bytes);
        if (info && info->key == *key) {
            if (auto existing = texture::decode_texture_file(*bytes, support)) {
                return LoadedTexture{.texture = std::move(*existing), .cooked = false};
            }
        }
    }
    const auto cooked = cook_texture(def, definition_file);
    if (!cooked) {
        return std::unexpected(cooked.error());
    }
    if (auto written = write_file(cooked_file, cooked->file); !written) {
        return std::unexpected(std::move(written.error()));
    }
    auto texture = texture::decode_texture_file(cooked->file, support);
    if (!texture) {
        return std::unexpected(std::move(texture.error()));
    }
    return LoadedTexture{.texture = std::move(*texture), .cooked = true};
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
    if (auto written = geometry::write_mesh_file(cooked_file, cooked->mesh, cooked->key,
                                                 cooked->detail, cooked->rig);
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

namespace {

/// Cooks one asset: `current` says whether `target` is up to date, `cook` makes it.
template <class Current, class Cook>
void cook_one(CookReport& report, const std::filesystem::path& target, const CookOptions& options,
              const Current& current, const Cook& cook) {
    if (!options.force) {
        const Result<bool> is_current = current();
        if (!is_current) {
            report.error = is_current.error();
            return;
        }
        if (*is_current) {
            report.status = CookStatus::UpToDate;
        }
    }
    if (report.status != CookStatus::UpToDate) {
        if (options.check_only) {
            report.status = CookStatus::Stale;
            return;
        }
        if (Result<> cooked = cook(); !cooked) {
            report.error = std::move(cooked.error());
            return;
        }
        report.status = CookStatus::Cooked;
    }
    std::error_code error;
    report.file_bytes = std::filesystem::file_size(target, error);
}

void cook_one(CookReport& report, assets::AssetRegistry& registry, const assets::AssetInfo& info,
              const CookOptions& options) {
    if (info.type == "plato.Texture") {
        const auto def = registry.load_now<texture::TextureDef>(info.id);
        if (!def) {
            report.error = def.error();
            return;
        }
        const std::filesystem::path target = cooked_texture_path(options.out, info.name);
        cook_one(
            report, target, options, [&] { return is_up_to_date(**def, info.path, target); },
            [&]() -> Result<> {
                auto cooked = cook_texture(**def, info.path);
                if (!cooked) {
                    return std::unexpected(std::move(cooked.error()));
                }
                report.cooked_texture = std::move(*cooked);
                return write_file(target, report.cooked_texture->file);
            });
        return;
    }
    const auto def = registry.load_now<geometry::ImportedMeshDef>(info.id);
    if (!def) {
        report.error = def.error();
        return;
    }
    const std::filesystem::path target = cooked_path(options.out, info.name);
    cook_one(
        report, target, options, [&] { return is_up_to_date(**def, info.path, target); },
        [&]() -> Result<> {
            auto cooked = cook_mesh(**def, info.path);
            if (!cooked) {
                return std::unexpected(std::move(cooked.error()));
            }
            report.cooked = std::move(*cooked);
            return geometry::write_mesh_file(target, report.cooked->mesh, report.cooked->key,
                                             report.cooked->detail, report.cooked->rig);
        });
}

} // namespace

std::vector<CookReport> cook_assets(assets::AssetRegistry& registry, const CookOptions& options) {
    PLATO_PROFILE_ZONE("cook::cook_assets");
    std::vector<CookReport> reports;
    for (const assets::AssetInfo* info : registry.assets()) {
        if (info->type != "plato.ImportedMesh" && info->type != "plato.Texture") {
            continue;
        }
        CookReport& report = reports.emplace_back();
        report.name = info->name;
        const Stopwatch timer;
        cook_one(report, registry, *info, options);
        report.seconds = timer.elapsed_seconds();
    }
    return reports;
}

} // namespace plato::cook
