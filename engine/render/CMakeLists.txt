# plato::render: draws frames on top of plato::rhi: frame architecture, shader library
# (hot reload), meshes with a reverse-Z depth buffer, which of their parts are drawn (chosen
# on the GPU), camera, materials, debug lines,
# sun shadows (cascaded shadow maps), a baked sky, point-sprite stars and
# particle clouds from GPU buffers, planet terrain in patches, what lies in space between
# things (air, rings, nebulae, plumes) and before the sun, the film (bloom, exposure,
# tone curves), and the render graph that orders and synchronises a frame's passes.

find_package(Threads REQUIRED)
add_library(plato_render
    src/atmosphere.cpp
    src/camera.cpp
    src/camera_path.cpp
    src/cull_pass.cpp
    src/debug_draw.cpp
    src/debug_pass.cpp
    src/depth_pyramid.cpp
    src/effect_defs.cpp
    src/environment.cpp
    src/exposure.cpp
    src/film_pass.cpp
    src/graph_plan.cpp
    src/lit_set.cpp
    src/material.cpp
    src/media_pass.cpp
    src/mesh_pass.cpp
    src/nebula_volume.cpp
    src/octree_pass.cpp
    src/particle_pass.cpp
    src/ray_scene.cpp
    src/render_graph.cpp
    src/renderer.cpp
    src/rings.cpp
    src/shader_library.cpp
    src/shader_pipeline.cpp
    src/shadow_cascades.cpp
    src/shadow_pass.cpp
    src/skin_pass.cpp
    src/sky_pass.cpp
    src/space.cpp
    src/space_data.cpp
    src/starfield.cpp
    src/terrain_pass.cpp
)
add_library(plato::render ALIAS plato_render)

target_include_directories(plato_render PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_render PUBLIC plato::core plato::geometry plato::platform plato::reflect plato::rhi plato::texture
    PRIVATE Threads::Threads)

plato_set_compile_options(plato_render)

# Engine shaders, compiled to <build>/bin/shaders/*.spv. Apps that render depend on
# this target so the shaders are always up to date.
plato_add_shaders(plato_render_shaders
    SOURCES      shaders/air.slang shaders/background.slang shaders/bloom.slang
                 shaders/cull.slang shaders/debug.slang shaders/depth_pyramid.slang
                 shaders/film.slang shaders/nebula.slang shaders/nebula_bake.slang
                 shaders/particles.slang shaders/plume.slang shaders/skin.slang
                 shaders/sky_bake.slang shaders/sky_light.slang shaders/stars.slang
    INCLUDE_DIRS shaders/lib
)
# These add large numbers that cancel, in an order that matters: vertices would jitter, and
# cracks open between patches of terrain, if the compiler changed it. (41012: "profile
# implicitly upgraded", which it says of any shader that takes derivatives.)
plato_add_shaders(plato_precise_shaders
    SOURCES      shaders/mesh.slang shaders/mesh_rays.slang shaders/terrain.slang
                 shaders/terrain_rays.slang shaders/voxels.slang shaders/voxels_rays.slang
    INCLUDE_DIRS shaders/lib
    FLAGS        -fp-mode precise -Wno-41012
)
add_dependencies(plato_render plato_render_shaders plato_precise_shaders)
