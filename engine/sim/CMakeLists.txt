# plato::sim: the simulation's own model of space and time. So far: reference frames
# (a tree of frames, conversions between them, frames as ECS entities) and integrators
# (five methods behind one IntegratorDef). N-body gravity and orbits follow (Phase 4). Never depends on render, rhi, platform
# or ui: headless runs and tests use it as it is.

add_library(plato_sim
    src/frame_tree.cpp
    src/frames.cpp
    src/integrators.cpp
)
add_library(plato::sim ALIAS plato_sim)

target_include_directories(plato_sim PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_sim PUBLIC plato::core plato::reflect plato::ecs)

plato_set_compile_options(plato_sim)
