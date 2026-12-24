# plato::voxel: chunked voxel volumes (palette-compressed 32^3 chunks in a hash map),
# greedy meshing to geometry::MeshData, sparse octrees (geometry::Octree), FastNoise2 generation, edits and ray casts.
# No GPU: apps upload the meshes. See ADR 0016.

add_library(plato_voxel
    src/boxes.cpp
    src/chunk.cpp
    src/generator.cpp
    src/mesher.cpp
    src/meshing_queue.cpp
    src/octree_builder.cpp
    src/volume.cpp
    src/voxel_body.cpp
)
add_library(plato::voxel ALIAS plato_voxel)

target_include_directories(plato_voxel PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_voxel
    PUBLIC plato::core plato::geometry plato::reflect
    PRIVATE FastNoise2::FastNoise
)

plato_set_compile_options(plato_voxel)
