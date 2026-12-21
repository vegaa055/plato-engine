#include <plato/reflect/registry.hpp>
#include <plato/voxel/voxel_body.hpp>

#include <algorithm>
#include <cmath>
#include <set>

namespace plato::voxel {

Result<> VoxelBodyDef::validate() const {
    if (!(voxel_size >= 0.001 && voxel_size <= 1000.0)) {
        return fail(ErrorCode::InvalidData, "voxel_size must be 0.001-1000 m, not {}", voxel_size);
    }
    if (!(radius > 0.0) || !(roughness >= 0.0 && roughness < 1.0)) {
        return fail(ErrorCode::InvalidData,
                    "radius must be positive and roughness in [0, 1) (radius {}, roughness {})",
                    radius, roughness);
    }
    if (2.0 * radius * (1.0 + roughness) / voxel_size > 4096.0) {
        return fail(ErrorCode::InvalidData,
                    "at most 4096 voxels across: a radius of {} m needs voxels of at least {} m",
                    radius, 2.0 * radius * (1.0 + roughness) / 4096.0);
    }
    if (!(frequency > 0.0) || octaves < 1 || octaves > 12 || !(crust_depth >= 0.0) ||
        !(vein_frequency > 0.0) || !(vein_width >= 0.0)) {
        return fail(ErrorCode::InvalidData,
                    "frequencies must be positive, octaves 1-12, crust depth and vein width "
                    "not negative");
    }
    if (types.empty() || types.size() > 1000) {
        return fail(ErrorCode::InvalidData, "1-1000 voxel types, not {}", types.size());
    }
    std::set<std::string_view> names;
    for (const VoxelType& type : types) {
        if (type.name.empty() || !names.insert(type.name).second) {
            return fail(ErrorCode::InvalidData,
                        "voxel type names must be unique and not empty ('{}')", type.name);
        }
        if (!(type.strength > 0.0)) {
            return fail(ErrorCode::InvalidData,
                        "voxel type '{}': strength must be above 0 J/m^3, not {}", type.name,
                        type.strength);
        }
    }
    for (const auto& [role, name] : {std::pair{"surface", &surface}, {"interior", &interior}}) {
        if (id_of(*name) == empty_voxel) {
            return fail(ErrorCode::InvalidData, "{} '{}' is not one of the types", role, *name);
        }
    }
    if (!vein.empty() && id_of(vein) == empty_voxel) {
        return fail(ErrorCode::InvalidData, "vein '{}' is not one of the types", vein);
    }
    return {};
}

VoxelId VoxelBodyDef::id_of(std::string_view name) const noexcept {
    const auto found = std::ranges::find(types, name, &VoxelType::name);
    return found == types.end() || name.empty() ? empty_voxel
                                                : static_cast<VoxelId>(found - types.begin() + 1);
}

std::vector<vec3> VoxelBodyDef::colors() const {
    std::vector<vec3> out;
    out.reserve(types.size() + 1);
    out.emplace_back(0.0F);
    for (const VoxelType& type : types) {
        out.push_back(type.color);
    }
    return out;
}

Result<> register_types(reflect::TypeRegistry& types) {
    if (auto added = types.add<VoxelType>("plato.VoxelType"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    if (auto added = types.add<VoxelBodyDef>("plato.VoxelBody"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    return {};
}

} // namespace plato::voxel
