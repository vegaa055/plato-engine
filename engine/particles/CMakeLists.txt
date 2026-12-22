# plato::particles: moves particle clouds of 10^5 to 10^6 on the GPU (Vulkan compute).
# plato::sim says what they are and which steps are due; plato::render draws them from the
# buffers kept here.

add_library(plato_particles
    src/solver.cpp
)
add_library(plato::particles ALIAS plato_particles)

target_include_directories(plato_particles PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_particles PUBLIC plato::core plato::sim plato::rhi plato::render)

plato_set_compile_options(plato_particles)

plato_add_shaders(plato_particles_shaders
    SOURCES      shaders/particle_pull.slang
    INCLUDE_DIRS ../render/shaders/lib # the particle's layout, shared with its drawing
)
plato_add_shaders(plato_particles_exact_shaders
    SOURCES      shaders/particle_drift.slang
    INCLUDE_DIRS ../render/shaders/lib
    FLAGS        -fp-mode precise # it relies on exact rounding
)
add_dependencies(plato_particles plato_particles_shaders plato_particles_exact_shaders)
