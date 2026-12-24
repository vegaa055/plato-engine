# plato::geometry: meshes as plain CPU data and the procedural generators that make
# them (primitives, asteroids), skeletons and animations, with shapes as reflected definitions; optimising meshes
# and the cooked .pmesh format (meshoptimizer, private). Below render, so voxels and
# physics can make and read meshes without the GPU.

add_library(plato_geometry
    src/asteroid.cpp
    src/imported_mesh.cpp
    src/mesh_data.cpp
    src/mesh_file.cpp
    src/mesh_optimize.cpp
    src/meshlets.cpp
    src/octree.cpp
    src/primitives.cpp
    src/shape.cpp
    src/skeleton.cpp
    src/terrain_patch.cpp
)
add_library(plato::geometry ALIAS plato_geometry)

target_include_directories(plato_geometry PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_geometry PUBLIC plato::core plato::reflect
                                     PRIVATE meshoptimizer::meshoptimizer)

plato_set_compile_options(plato_geometry)
