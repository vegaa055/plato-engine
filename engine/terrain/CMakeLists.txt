# plato::terrain: planets' surfaces: heights from noise and heightmaps, a cube-sphere
# quadtree of patches chosen by distance, and patches made on worker threads. No GPU:
# plato::render draws the patches. See ADR 0035.

add_library(plato_terrain
    src/cube_sphere.cpp
    src/ground.cpp
    src/patch.cpp
    src/patch_queue.cpp
    src/patch_tree.cpp
    src/surface.cpp
    src/surface_library.cpp
    src/terrain_def.cpp
)
add_library(plato::terrain ALIAS plato_terrain)

target_include_directories(plato_terrain PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_terrain PUBLIC plato::core plato::geometry plato::reflect)

plato_set_compile_options(plato_terrain)
# As in plato::sim: bodies land on these heights (ADR 0039), so they match across machines.
if(NOT MSVC)
    target_compile_options(plato_terrain PRIVATE -ffp-contract=off)
endif()
