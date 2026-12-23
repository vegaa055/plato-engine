#include <plato/reflect/registry.hpp>
#include <plato/render/environment.hpp>
#include <plato/render/material.hpp>
#include <plato/render/space.hpp>
#include <plato/render/starfield.hpp>

#include <array>
#include <cmath>
#include <utility>

namespace plato::render {

namespace {

constexpr std::array<std::pair<std::string_view, ShadingModel>, shading_model_count> models = {{
    {"unlit", ShadingModel::Unlit},
    {"lambert", ShadingModel::Lambert},
    {"blinn_phong", ShadingModel::BlinnPhong},
    {"pbr", ShadingModel::Pbr},
}};

bool unit(f32 value) {
    return value >= 0.0F && value <= 1.0F;
}

bool unit(const vec3& value) {
    return unit(value.x) && unit(value.y) && unit(value.z);
}

} // namespace

Result<ShadingModel> parse_shading(std::string_view name) {
    for (const auto& [text, model] : models) {
        if (text == name) {
            return model;
        }
    }
    return fail(ErrorCode::InvalidData, "unknown shading '{}' (unlit, lambert, blinn_phong or pbr)",
                name);
}

Result<MaterialBlend> parse_blend(std::string_view name) {
    if (name == "opaque") {
        return MaterialBlend::Opaque;
    }
    if (name == "additive") {
        return MaterialBlend::Additive;
    }
    return fail(ErrorCode::InvalidData, "unknown blend '{}' (opaque or additive)", name);
}

std::string_view to_string(ShadingModel model) noexcept {
    return models[static_cast<usize>(model)].first;
}

Result<> MaterialDef::validate() const {
    if (auto parsed = parse_shading(shading); !parsed) {
        return std::unexpected(std::move(parsed.error()));
    }
    if (auto parsed = parse_blend(blend); !parsed) {
        return std::unexpected(std::move(parsed.error()));
    }
    if (!unit(base_color)) {
        return fail(ErrorCode::InvalidData, "base_color must be 0-1 on every channel");
    }
    if (!unit(roughness) || !unit(metallic) || !unit(specular)) {
        return fail(ErrorCode::InvalidData, "roughness, metallic and specular must be 0-1");
    }
    if (!(shininess >= 1.0F && shininess <= 4096.0F)) {
        return fail(ErrorCode::InvalidData, "shininess must be 1-4096, not {}", shininess);
    }
    if (!(emissive.x >= 0.0F && emissive.y >= 0.0F && emissive.z >= 0.0F) ||
        !(emissive.x <= 1e4F && emissive.y <= 1e4F && emissive.z <= 1e4F)) {
        return fail(ErrorCode::InvalidData, "emissive must be 0-10000 on every channel");
    }
    if (!(std::abs(uv_scale.x) <= 1e4F && std::abs(uv_scale.y) <= 1e4F)) {
        return fail(ErrorCode::InvalidData, "uv_scale must be within 10000");
    }
    if (!(normal_strength >= 0.0F && normal_strength <= 4.0F)) {
        return fail(ErrorCode::InvalidData, "normal_strength must be 0-4, not {}", normal_strength);
    }
    return {};
}

Result<> register_types(reflect::TypeRegistry& types) {
    if (auto added = types.add<MaterialDef>("plato.Material"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    if (auto added = types.add<EnvironmentDef>("plato.Environment"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    if (auto added = types.add<StarCatalogDef>("plato.StarCatalog"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    if (auto added = types.add<AtmosphereDef>("plato.Atmosphere"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    if (auto added = types.add<RingsDef>("plato.Rings"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    if (auto added = types.add<NebulaDef>("plato.Nebula"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    if (auto added = types.add<PlumeDef>("plato.Plume"); !added) {
        return std::unexpected(std::move(added.error()));
    }
    return {};
}

} // namespace plato::render
