# plato::physics: rigid bodies, through Jolt Physics (ADR 0026). Definitions
# (plato.RigidBodyDef, plato.ColliderDef), the plato.RigidBody component, one Jolt space
# per reference frame kept in step with the entities, gravity (ADR 0027), craft
# (plato.CraftDef, plato.ThrusterDef: ADR 0028), planets' solid ground
# (plato.GroundCollider: ADR 0039), and Jolt's jobs on the engine's job system. Jolt is linked privately and no public header includes it, so its defines
# and -m flags reach only these files. Never depends on render, rhi, platform or ui.

add_library(plato_physics
    src/bodies.cpp
    src/craft.cpp
    src/ground_shape.cpp
    src/jolt_jobs.cpp
    src/joints.cpp
    src/physics_world.cpp
    src/rail_switch.cpp
)
add_library(plato::physics ALIAS plato_physics)

target_include_directories(plato_physics PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_physics
    PUBLIC plato::core plato::reflect plato::assets plato::ecs plato::sim plato::voxel
           plato::terrain
    PRIVATE Jolt)

plato_set_compile_options(plato_physics)
# As in plato::sim: no fused multiply-adds, so results match across machines.
if(NOT MSVC)
    target_compile_options(plato_physics PRIVATE -ffp-contract=off)
endif()
