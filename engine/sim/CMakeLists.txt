# plato::sim: the simulation's own model of space and time. So far: reference frames
# (a tree of frames, conversions between them, frames as ECS entities), integrators
# (five methods behind one IntegratorDef), N-body gravity (a SIMD, job-parallel kernel, a
# Barnes-Hut tree; GravitySystem entities; Plummer spheres to start from), particle
# systems (what the GPU is to do: plato::particles does it), diagnostics (probes of energy
# and momentum) and orbits (conics, patched conics, bodies on rails). Never depends on render, rhi, platform or ui: headless
# runs and tests use it as it is.

add_library(plato_sim
    src/cluster.cpp
    src/diagnostics.cpp
    src/frame_tree.cpp
    src/frames.cpp
    src/gravity.cpp
    src/gravity_tree.cpp
    src/integrators.cpp
    src/nbody.cpp
    src/orbit.cpp
    src/particles.cpp
    src/patched_conics.cpp
    src/rails.cpp
    src/scenario.cpp
)
add_library(plato::sim ALIAS plato_sim)

target_include_directories(plato_sim PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_sim PUBLIC plato::core plato::reflect plato::ecs plato::assets)

plato_set_compile_options(plato_sim)
# Determinism (ADR 0021): never fuse a multiply and an add, which would round differently
# on machines (or builds) with FMA from those without.
if(NOT MSVC)
    target_compile_options(plato_sim PRIVATE -ffp-contract=off)
endif()
