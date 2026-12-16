# plato::core: the bottom layer. Depends on the standard library and GLM, and privately
# on enkiTS behind core/jobs.hpp (and, when PLATO_ENABLE_TRACY is on, the Tracy client
# behind core/profile.hpp).

add_library(plato_core
    src/assert.cpp
    src/file.cpp
    src/file_watcher.cpp
    src/fixed_step.cpp
    src/id.cpp
    src/jobs.cpp
    src/noise.cpp
    src/log.cpp
    src/memory/arena.cpp
    src/memory/pool.cpp
    src/platform.cpp
)
add_library(plato::core ALIAS plato_core)

configure_file(version.hpp.in
    ${CMAKE_CURRENT_BINARY_DIR}/generated/include/plato/core/version.hpp
    @ONLY)

target_include_directories(plato_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${CMAKE_CURRENT_BINARY_DIR}/generated/include
)

target_link_libraries(plato_core PUBLIC glm::glm PRIVATE enkiTS)

# GLM settings must be identical in every translation unit, so they are
# PUBLIC and travel with plato::core to everything that links it.
target_compile_definitions(plato_core PUBLIC
    GLM_FORCE_DEPTH_ZERO_TO_ONE   # Vulkan clip space depth is [0, 1]
    GLM_FORCE_EXPLICIT_CTOR       # no silent dvec3 <-> vec3 conversions (precision rule)
)

if(PLATO_ENABLE_TRACY)
    target_link_libraries(plato_core PUBLIC Tracy::TracyClient)
    target_compile_definitions(plato_core PUBLIC PLATO_TRACY=1)
endif()

plato_set_compile_options(plato_core)
