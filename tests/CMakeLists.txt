find_package(Threads REQUIRED)

# --- plato::core --------------------------------------------------------------
add_executable(plato_core_tests
    main.cpp
    core/test_arena.cpp
    core/test_assert.cpp
    core/test_file.cpp
    core/test_fixed_step.cpp
    core/test_id.cpp
    core/test_log.cpp
    core/test_math.cpp
    core/test_pool.cpp
    core/test_result.cpp
    core/test_ring_buffer.cpp
    core/test_slot_map.cpp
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
    platform/test_platform.cpp
)
target_include_directories(plato_platform_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plato_platform_tests PRIVATE plato::platform SDL3::SDL3 doctest::doctest)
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
    rhi/test_deletion_queue.cpp
    rhi/test_device.cpp
    rhi/test_gpu_selection.cpp
    rhi/test_timeline.cpp
)
target_include_directories(plato_rhi_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plato_rhi_tests PRIVATE plato::rhi doctest::doctest)
plato_set_compile_options(plato_rhi_tests)
add_test(NAME plato_rhi_tests COMMAND plato_rhi_tests)
