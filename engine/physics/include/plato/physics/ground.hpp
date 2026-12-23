// Solid ground (ADR 0039): a planet's terrain (ADR 0035) that rigid bodies land on.
//
//   { "name": "Selene",
//     "components": { "plato.ReferenceFrame": {},
//                     "plato.GravitySource": { "gm": 4.9e12, "radius": 1.7374e6 },
//                     "plato.GroundCollider": { "terrain": "terrain.selene" } } }
//
// The ground is in its entity's frame: an entity that is itself a plato.ReferenceFrame is
// that frame's origin; any other sits in its parent's (a frame, or the world) where its
// plato.Transform puts it. Only bodies simulated in that same frame meet it, so give the
// frame an extent that brings them in (ADR 0032) well above its highest mountains. A planet
// that turns is a turning frame; one whose Transform moves has its ground made again.
//
// A planet's ground is far too much to hold, so only what lies under a body is made: before
// each step, each dynamic body near the ground has the finest patches (terrain::patch_at's
// deepest level) for a little way around it, exactly as its place and speed ask for. They
// are made then, on every thread, never "when ready": a run is the same every time. Asleep,
// it keeps those it rests on. The surface is what is drawn, water included: the sea is hard.
//
// Near the ground a body is stopped however fast it falls (it is swept through its step, as
// quality "continuous" is). One found wholly below the ground (put there, or pushed through)
// is set back on it, and the log says so.
#pragma once

#include <plato/assets/asset_ref.hpp>
#include <plato/core/math.hpp>
#include <plato/core/result.hpp>
#include <plato/core/types.hpp>
#include <plato/ecs/world.hpp>
#include <plato/terrain/terrain_def.hpp>

namespace plato::physics {

/// plato.GroundCollider: the entity's terrain is solid. Its scale is not used.
struct GroundCollider {
    assets::AssetRef<terrain::TerrainDef> terrain; ///< a plato.Terrain
    f64 friction = 0.8;
    f64 restitution = 0.0;

    [[nodiscard]] Result<> validate() const;
};

/// The ground nearest to a place.
struct GroundBelow {
    ecs::Entity ground = ecs::null_entity; ///< the entity with the plato.GroundCollider
    dvec3 up{0.0, 1.0, 0.0}; ///< away from the planet's centre, unit, in the frame asked about
    f64 altitude = 0.0;      ///< m above the ground (or the sea) straight below
};

} // namespace plato::physics
