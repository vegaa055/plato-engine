# plato::geometry: meshes as plain CPU data and the procedural generators that make
# them (primitives, asteroids), with shapes as reflected definitions. Below render, so
# voxels and physics can make and read meshes without the GPU.

add_library(plato_geometry
    src/asteroid.cpp
    src/mesh_data.cpp
    src/primitives.cpp
    src/shape.cpp
)
add_library(plato::geometry ALIAS plato_geometry)

target_include_directories(plato_geometry PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_geometry PUBLIC plato::core plato::reflect)

plato_set_compile_options(plato_geometry)
