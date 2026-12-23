// Imported meshes as data: a definition naming a glTF file and how to bring it in.
//
//   assets/sandbox/models/station.mesh.json
//   {
//     "$type": "plato.ImportedMesh@1",
//     "$id": "sandbox.meshes.station",
//     "source": "station.glb",
//     "scale": 1.0
//   }
//
// The cooker (plato::cook, the plato-cook tool) turns it into a .pmesh file
// (mesh_file.hpp) named after the asset; programs load that. The definition is here,
// with the mesh data, so a program that only loads cooked meshes needs neither the
// importer nor the source files.
#pragma once

#include <plato/core/math.hpp>
#include <plato/core/result.hpp>

#include <string>

namespace plato::geometry {

/// plato.ImportedMesh@1.
struct ImportedMeshDef {
    /// The .gltf or .glb file, relative to the definition's folder.
    std::string source;
    /// A glTF mesh by name: its primitives, in the mesh's own frame. Empty: the whole
    /// default scene, every node's mesh placed by its transform.
    std::string mesh = {};
    f32 scale = 1.0F; ///< metres per source unit (0.01 for centimetres)
    /// The source's up axis, "y" (glTF's, and Plato's) or "z" (turned so +z is +y).
    std::string up = "y";
    bool center = false;  ///< move the middle of the bounds to the origin
    bool flat = false;    ///< flat shading: faceted, one colour per face
    vec3 color{1.0F};     ///< multiplies the source's colours (linear RGB)
    bool optimize = true; ///< reorder for the GPU (lossless; geometry::optimize)
    /// Keep this share of the triangles (geometry::simplify); 1 keeps them all.
    f32 simplify = 1.0F;
    f32 simplify_error = 0.01F; ///< the most the surface may move, relative to its size
    /// The most levels of detail it is cooked in, itself included (build_detail): 1 for a
    /// mesh that has to look the same from afar.
    u32 levels = 10;
    /// Keep what moves it: the skeleton of a skinned mesh, nodes that animations move,
    /// and the animations. Without this it is as the file has it at rest.
    bool animated = false;

    [[nodiscard]] Result<> validate() const;
};

} // namespace plato::geometry
