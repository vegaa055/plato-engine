find_package(Threads REQUIRED)

# doctest otherwise only declares std::ostream, and printing a std::string_view in a check
# then fails to compile on MSVC unless something else happened to include <ostream>.
add_compile_definitions(DOCTEST_CONFIG_USE_STD_HEADERS)

# --- plato::core --------------------------------------------------------------
add_executable(plato_core_tests
    main.cpp
    core/test_arena.cpp
    core/test_assert.cpp
    core/test_file.cpp
    core/test_file_watcher.cpp
    core/test_fixed_step.cpp
    core/test_id.cpp
    core/test_jobs.cpp
    core/test_log.cpp
    core/test_math.cpp
    core/test_pool.cpp
    core/test_result.cpp
    core/test_ring_buffer.cpp
    core/test_slot_map.cpp
    core/test_thinned_history.cpp
    core/test_triple_buffer.cpp
    core/test_units.cpp
)
target_include_directories(plato_core_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plato_core_tests PRIVATE plato::core doctest::doctest Threads::Threads)
plato_set_compile_options(plato_core_tests)
add_test(NAME plato_core_tests COMMAND plato_core_tests)

# --- plato::platform ----------------------------------------------------------
# Links SDL3 directly as well: the tests push synthetic SDL events.
add_executable(plato_platform_tests
    main.cpp
    platform/test_actions.cpp
    platform/test_input.cpp
    platform/test_os.cpp
    platform/test_platform.cpp
)
target_include_directories(plato_platform_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plato_platform_tests PRIVATE plato::platform SDL3::SDL3 doctest::doctest)
target_compile_definitions(plato_platform_tests PRIVATE PLATO_CMAKE_COMMAND="${CMAKE_COMMAND}")
plato_set_compile_options(plato_platform_tests)
add_test(NAME plato_platform_tests COMMAND plato_platform_tests)

# --- plato::runtime -----------------------------------------------------------
add_executable(plato_runtime_tests
    main.cpp
    runtime/test_main_loop.cpp
)
target_include_directories(plato_runtime_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plato_runtime_tests PRIVATE plato::runtime SDL3::SDL3 doctest::doctest)
plato_set_compile_options(plato_runtime_tests)
add_test(NAME plato_runtime_tests COMMAND plato_runtime_tests)

# --- plato::rhi ---------------------------------------------------------------
add_executable(plato_rhi_tests
    main.cpp
    rhi/test_acceleration_structure.cpp
    rhi/test_buffer.cpp
    rhi/test_buffer_heap.cpp
    rhi/test_compute_pipeline.cpp
    rhi/test_deletion_queue.cpp
    rhi/test_gpu_profiler.cpp
    rhi/test_device.cpp
    rhi/test_gpu_selection.cpp
    rhi/test_shader.cpp
    rhi/test_timeline.cpp
)
target_include_directories(plato_rhi_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plato_rhi_tests PRIVATE plato::rhi doctest::doctest)
plato_set_compile_options(plato_rhi_tests)
add_test(NAME plato_rhi_tests COMMAND plato_rhi_tests)

# Test shaders, compiled like the engine's (skipped, with the tests, without slangc).
set(PLATO_TEST_SHADER_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders)
plato_add_shaders(plato_test_shaders
    SOURCES    shaders/reflect_test.slang shaders/pipeline_test.slang
               shaders/compute_test.slang shaders/compute_bound_test.slang
    OUTPUT_DIR ${PLATO_TEST_SHADER_DIR}
)
add_dependencies(plato_rhi_tests plato_test_shaders)
target_compile_definitions(plato_rhi_tests PRIVATE PLATO_TEST_SHADER_DIR="${PLATO_TEST_SHADER_DIR}")

# --- plato::geometry: primitives, asteroids, shapes, noise, optimising, .pmesh files ---
add_executable(plato_geometry_tests
    main.cpp
    geometry/test_geometry.cpp
    geometry/test_mesh_files.cpp
    geometry/test_meshlets.cpp
    geometry/test_octree.cpp
    geometry/test_skeleton.cpp
)
target_link_libraries(plato_geometry_tests PRIVATE plato::geometry doctest::doctest)
plato_set_compile_options(plato_geometry_tests)
add_test(NAME plato_geometry_tests COMMAND plato_geometry_tests)

# --- plato::cook: glTF import, cook keys, the cooker -------------------------------
add_executable(plato_cook_tests
    main.cpp
    cook/test_cook.cpp
    cook/test_textures.cpp
)
target_link_libraries(plato_cook_tests PRIVATE plato::cook doctest::doctest)
target_compile_definitions(plato_cook_tests PRIVATE PLATO_ASSET_ROOT="${PROJECT_SOURCE_DIR}/assets")
plato_set_compile_options(plato_cook_tests)
add_test(NAME plato_cook_tests COMMAND plato_cook_tests)

# --- plato::voxel: chunks, volumes, greedy meshing, generation ---------------------
add_executable(plato_voxel_tests
    main.cpp
    voxel/test_boxes.cpp
    voxel/test_octree_builder.cpp
    voxel/test_voxel.cpp
)
target_link_libraries(plato_voxel_tests PRIVATE plato::voxel doctest::doctest)
plato_set_compile_options(plato_voxel_tests)
add_test(NAME plato_voxel_tests COMMAND plato_voxel_tests)

# --- plato::terrain: cube-sphere, surfaces, patches, choosing them, no cracks --------
add_executable(plato_terrain_tests
    main.cpp
    terrain/test_ground.cpp
    terrain/test_patch_tree.cpp
    terrain/test_terrain.cpp
)
target_link_libraries(plato_terrain_tests PRIVATE plato::terrain doctest::doctest)
plato_set_compile_options(plato_terrain_tests)
# Two runs of it, side by side: checking whole planets for cracks takes a while in Debug.
add_test(NAME plato_terrain_tests COMMAND plato_terrain_tests -sfe=*test_patch_tree.cpp)
add_test(NAME plato_patch_tree_tests COMMAND plato_terrain_tests -sf=*test_patch_tree.cpp)

# --- plato::render ------------------------------------------------------------
add_executable(plato_render_tests
    main.cpp
    render/test_camera.cpp
    render/test_camera_path.cpp
    render/test_culling.cpp
    render/test_debug_draw.cpp
    render/test_graph_plan.cpp
    render/test_mesh.cpp
    render/test_particles.cpp
    render/test_rays.cpp
    render/test_film.cpp
    render/test_render_graph.cpp
    render/test_shader_library.cpp
    render/test_space_effects.cpp
    render/test_space_look.cpp
    render/test_terrain.cpp
)
target_include_directories(plato_render_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/engine/render/src # internal headers under test
)
target_link_libraries(plato_render_tests PRIVATE plato::render plato::voxel doctest::doctest)
target_compile_definitions(plato_render_tests PRIVATE
    PLATO_ASSET_ROOT="${PROJECT_SOURCE_DIR}/assets"
    PLATO_SLANGC="${PLATO_SLANGC}")
plato_set_compile_options(plato_render_tests)
add_test(NAME plato_render_tests COMMAND plato_render_tests)

# --- reflect: type registry, JSON and binary files, migrations ----------------------
add_executable(plato_reflect_tests
    main.cpp
    reflect/test_reflect.cpp
)
target_link_libraries(plato_reflect_tests PRIVATE plato::reflect doctest::doctest)
plato_set_compile_options(plato_reflect_tests)
add_test(NAME plato_reflect_tests COMMAND plato_reflect_tests)

# --- assets: the index, handles, background loads, hot reload -----------------------
add_executable(plato_assets_tests
    main.cpp
    assets/test_assets.cpp
)
target_link_libraries(plato_assets_tests PRIVATE plato::assets doctest::doctest)
plato_set_compile_options(plato_assets_tests)
add_test(NAME plato_assets_tests COMMAND plato_assets_tests)

# --- ecs: world, hierarchy, transforms, schedule, commands, world files -----------
add_executable(plato_ecs_tests
    main.cpp
    ecs/test_commands.cpp
    ecs/test_events.cpp
    ecs/test_hierarchy.cpp
    ecs/test_parallel.cpp
    ecs/test_transform.cpp
    ecs/test_world_file.cpp
)
target_link_libraries(plato_ecs_tests PRIVATE plato::ecs doctest::doctest)
plato_set_compile_options(plato_ecs_tests)
add_test(NAME plato_ecs_tests COMMAND plato_ecs_tests)

# --- sim: reference frames, integrators, N-body gravity, diagnostics, orbits,
# --- time warp -------------------------------------------------------------------
add_executable(plato_sim_tests
    main.cpp
    sim/test_diagnostics.cpp
    sim/test_frame_tree.cpp
    sim/test_frames.cpp
    sim/test_gravity.cpp
    sim/test_gravity_tree.cpp
    sim/test_integrators.cpp
    sim/test_orbit.cpp
    sim/test_particles.cpp
    sim/test_patched_conics.cpp
    sim/test_rails.cpp
    sim/test_scenario.cpp
    sim/test_time_warp.cpp
)
target_link_libraries(plato_sim_tests PRIVATE plato::sim doctest::doctest)
target_compile_definitions(plato_sim_tests PRIVATE PLATO_ASSET_ROOT="${PROJECT_SOURCE_DIR}/assets")
plato_set_compile_options(plato_sim_tests)
add_test(NAME plato_sim_tests COMMAND plato_sim_tests)

# --- particles: the GPU solver against the CPU (skipped without a GPU) -------------
add_executable(plato_particles_tests
    main.cpp
    particles/test_solver.cpp
)
target_link_libraries(plato_particles_tests PRIVATE plato::particles doctest::doctest)
target_compile_definitions(plato_particles_tests PRIVATE
    PLATO_PARTICLE_SHADER_DIR="${PLATO_SHADER_OUTPUT_DIR}")
plato_set_compile_options(plato_particles_tests)
add_test(NAME plato_particles_tests COMMAND plato_particles_tests)

# --- physics: rigid bodies through Jolt -----------------------------------------
# Links Jolt directly as well: one test is of what runs its jobs, which is internal.
add_executable(plato_physics_tests
    main.cpp
    physics/test_collision.cpp
    physics/test_craft.cpp
    physics/test_crossing.cpp
    physics/test_gravity.cpp
    physics/test_ground.cpp
    physics/test_jolt_jobs.cpp
    physics/test_joints.cpp
    physics/test_physics.cpp
    physics/test_rails.cpp
)
target_include_directories(plato_physics_tests PRIVATE
    ${PROJECT_SOURCE_DIR}/engine/physics/src) # internal headers under test
target_link_libraries(plato_physics_tests PRIVATE plato::physics Jolt doctest::doctest)
plato_set_compile_options(plato_physics_tests)
add_test(NAME plato_physics_tests COMMAND plato_physics_tests)

# --- plato::astro -------------------------------------------------------------
# Links CSPICE directly as well: the tests compare our time scales with its. And render, for how
# much of the sun an eclipse leaves.
add_executable(plato_astro_tests
    main.cpp
    astro/test_ephemeris.cpp
    astro/test_real_solar_system.cpp
    astro/test_time_scales.cpp
)
target_include_directories(plato_astro_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plato_astro_tests PRIVATE plato::astro plato::render plato_cspice doctest::doctest)
target_compile_definitions(plato_astro_tests PRIVATE
    PLATO_ASSET_ROOT="${PROJECT_SOURCE_DIR}/assets"
    PLATO_KERNELS="${PLATO_KERNEL_DIR}"
    PLATO_DOWNLOADS="${PLATO_DOWNLOAD_DIR}")
plato_set_compile_options(plato_astro_tests)
add_test(NAME plato_astro_tests COMMAND plato_astro_tests)

# --- simrun: the shipped scenarios, a little of each, as program runs -------------
add_test(NAME simrun_cluster_collision
         COMMAND plato_simrun ${PROJECT_SOURCE_DIR}/assets/scenarios/cluster_collision.scenario.json
                 --duration 0.25 --quiet)
add_test(NAME simrun_cockpit
         COMMAND plato_simrun ${PROJECT_SOURCE_DIR}/assets/scenarios/cockpit.scenario.json
                 --duration 86400 --quiet --assets ${PROJECT_SOURCE_DIR}/assets)
add_test(NAME simrun_depth_range
         COMMAND plato_simrun ${PROJECT_SOURCE_DIR}/assets/scenarios/depth_range.scenario.json
                 --duration 0.25 --quiet)
add_test(NAME simrun_galaxy_collision
         COMMAND plato_simrun ${PROJECT_SOURCE_DIR}/assets/scenarios/galaxy_collision.scenario.json
                 --duration 0.25 --quiet)
add_test(NAME simrun_nebula
         COMMAND plato_simrun ${PROJECT_SOURCE_DIR}/assets/scenarios/nebula.scenario.json
                 --duration 3600 --quiet)
add_test(NAME simrun_planet_rings
         COMMAND plato_simrun ${PROJECT_SOURCE_DIR}/assets/scenarios/planet_rings.scenario.json
                 --duration 86400 --quiet)
add_test(NAME simrun_planet_terrain
         COMMAND plato_simrun ${PROJECT_SOURCE_DIR}/assets/scenarios/planet_terrain.scenario.json
                 --duration 2592000 --quiet)
add_test(NAME simrun_real_solar_system
         COMMAND plato_simrun ${PROJECT_SOURCE_DIR}/assets/scenarios/real_solar_system.scenario.json
                 --date 2017-08-21T18:25:32Z --duration 2592000 --quiet
                 --assets ${PROJECT_SOURCE_DIR}/assets)
add_test(NAME simrun_ringed_planet
         COMMAND plato_simrun ${PROJECT_SOURCE_DIR}/assets/scenarios/ringed_planet.scenario.json
                 --duration 86400 --quiet)
add_test(NAME simrun_ship_in_orbit
         COMMAND plato_simrun ${PROJECT_SOURCE_DIR}/assets/scenarios/ship_in_orbit.scenario.json
                 --duration 60 --quiet)
add_test(NAME simrun_sun_earth_moon
         COMMAND plato_simrun ${PROJECT_SOURCE_DIR}/assets/scenarios/sun_earth_moon.scenario.json
                 --duration 2592000 --quiet --assets ${PROJECT_SOURCE_DIR}/assets)

# --- ui: stats widgets (ImGui without a window or GPU) ---------------------------
add_executable(plato_ui_tests
    main.cpp
    ui/test_inspector.cpp
    ui/test_stats.cpp
)
target_link_libraries(plato_ui_tests PRIVATE plato::ui doctest::doctest)
plato_set_compile_options(plato_ui_tests)
add_test(NAME plato_ui_tests COMMAND plato_ui_tests)
