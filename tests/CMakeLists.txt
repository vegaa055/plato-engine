find_package(Threads REQUIRED)

add_executable(plato_core_tests
    main.cpp
    core/test_arena.cpp
    core/test_assert.cpp
    core/test_file.cpp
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
