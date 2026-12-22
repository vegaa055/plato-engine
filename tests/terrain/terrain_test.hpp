// A planet small enough to test every patch of.
#pragma once

#include <plato/terrain/terrain_def.hpp>

inline plato::terrain::TerrainDef small_planet() {
    plato::terrain::TerrainDef def;
    def.radius = 3000.0;
    def.seed = 5;
    def.layers = {
        {.feature = 2500.0, .height = 300.0, .octaves = 6},
        {.kind = "ridged",
         .feature = 900.0,
         .height = 200.0,
         .octaves = 5,
         .fade_from = 0.0,
         .fade_to = 60.0},
        {.kind = "craters", .feature = 500.0, .height = 60.0, .octaves = 2, .density = 0.4}};
    def.sea = true;
    def.sea_level = -20.0;
    def.colors = {{.height = -20.0, .color = plato::vec3(0.4F, 0.3F, 0.2F)},
                  {.height = 200.0, .color = plato::vec3(0.8F)}};
    def.finest = 10.0;
    return def;
}
