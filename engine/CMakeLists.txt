# Engine modules. Order follows the dependency direction in docs/ARCHITECTURE.md:
# lower layers first.
add_subdirectory(core)
add_subdirectory(platform)
add_subdirectory(reflect)
add_subdirectory(assets)
add_subdirectory(geometry)
add_subdirectory(cook)
add_subdirectory(voxel)
add_subdirectory(ecs)
add_subdirectory(runtime)
add_subdirectory(rhi)
add_subdirectory(render)
add_subdirectory(ui)
