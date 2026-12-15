add_executable(plato_core_tests
    main.cpp
    core/test_assert.cpp
    core/test_file.cpp
    core/test_id.cpp
    core/test_log.cpp
    core/test_math.cpp
    core/test_result.cpp
    core/test_units.cpp
)
target_link_libraries(plato_core_tests PRIVATE plato::core doctest::doctest)
plato_set_compile_options(plato_core_tests)

add_test(NAME plato_core_tests COMMAND plato_core_tests)
