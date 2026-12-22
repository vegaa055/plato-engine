# plato::ecs: entities and components (EnTT), the transform hierarchy, the system
# schedule and its command buffer, and worlds and prefabs as data. Depends on
# plato::core, plato::reflect and plato::assets: no platform, GPU or renderer code.

add_library(plato_ecs
    src/commands.cpp
    src/events.cpp
    src/hierarchy.cpp
    src/key.cpp
    src/schedule.cpp
    src/transform.cpp
    src/types.cpp
    src/world.cpp
    src/world_file.cpp
)
add_library(plato::ecs ALIAS plato_ecs)

target_include_directories(plato_ecs PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_ecs PUBLIC plato::core plato::reflect plato::assets EnTT::EnTT)

plato_set_compile_options(plato_ecs)

# GCC's -Wnull-dereference (on in plato_set_compile_options) gives false positives in
# EnTT's lookups through a const registry at -O2 and above: it cannot see that a
# storage's page exists for a live entity. Every target that reads components
# instantiates those lookups, so the exception travels with plato::ecs. It must come
# after plato_set_compile_options, which turns the warning on.
target_compile_options(plato_ecs PUBLIC $<$<CXX_COMPILER_ID:GNU>:-Wno-null-dereference>)
