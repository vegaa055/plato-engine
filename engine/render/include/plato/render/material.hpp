// Materials: how a surface responds to light, as data.
//
//   assets/sandbox/materials/hull.material.json
//   {
//     "$type": "plato.Material@1",
//     "$id": "sandbox.materials.hull",
//     "shading": "pbr",
//     "base_color": [0.8, 0.78, 0.74],
//     "metallic": 0.85,
//     "roughness": 0.35
//   }
//
//   auto hull = renderer.create_material(def, "hull");     // Result<MaterialHandle>
//   instances.push_back({.mesh = ship, .material = *hull, ...});
//
// Shading models, from cheapest:
//   unlit        base colour (times vertex colour and tint) plus emissive; no lighting
//   lambert      diffuse only: matte
//   blinn_phong  diffuse plus a specular highlight (`specular`, `shininess`)
//   pbr          metallic-roughness: GGX highlights, Fresnel, reflections of the sky; gives
//                back all the light it gets, whatever its roughness
//                (`metallic`, `roughness`, `specular` = reflectance of non-metals)
// Every model adds `emissive`. A surface's colour is base_color x vertex colour x the
// instance's tint, all linear RGB.
//
// Each distinct (shading, double_sided, blend) gets its own pipeline, built the first
// time a material needs it. Instances without a material use the renderer's default:
// white lambert, which looks as meshes did before materials existed.
#pragma once

#include <plato/core/containers/handle.hpp>
#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>

#include <string>
#include <string_view>

namespace plato::reflect {
class TypeRegistry;
}

namespace plato::render {

enum class ShadingModel : u8 { Unlit, Lambert, BlinnPhong, Pbr };
inline constexpr u32 shading_model_count = 4;

enum class MaterialBlend : u8 {
    Opaque,   ///< writes depth
    Additive, ///< adds light (glows, exhaust); depth-tested, never writes depth
};

/// plato.Material@1.
struct MaterialDef {
    std::string shading = "pbr"; ///< unlit, lambert, blinn_phong or pbr
    vec3 base_color{1.0F};       ///< linear RGB (0-1): albedo, or a metal's reflectance
    f32 roughness = 0.6F;        ///< pbr: 0 mirror-smooth to 1 fully rough
    f32 metallic = 0.0F;         ///< pbr: 0 dielectric to 1 metal
    /// blinn_phong: highlight strength (0-1). pbr: a dielectric's reflectance, 0.5 being
    /// the common 4% at normal incidence.
    f32 specular = 0.5F;
    f32 shininess = 32.0F;        ///< blinn_phong: highlight exponent (1-4096)
    vec3 emissive{0.0F};          ///< linear RGB light given off; above 1 it glows (bloom)
    bool double_sided = false;    ///< draw back faces too (thin shells, open meshes)
    std::string blend = "opaque"; ///< opaque or additive

    [[nodiscard]] Result<> validate() const;
};

/// The shading model a definition names (validate() first).
[[nodiscard]] Result<ShadingModel> parse_shading(std::string_view name);
[[nodiscard]] Result<MaterialBlend> parse_blend(std::string_view name);
[[nodiscard]] std::string_view to_string(ShadingModel model) noexcept;

using MaterialHandle = Handle<struct MaterialTag>;

/// Registers plato.Material and plato.Environment (environment.hpp) with reflect.
Result<> register_types(reflect::TypeRegistry& types);

} // namespace plato::render
