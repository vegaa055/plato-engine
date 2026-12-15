# plato::runtime: the main loop that drives an Application (update, fixed-step
# simulate, render) on top of the platform layer.

add_library(plato_runtime
    src/main_loop.cpp
)
add_library(plato::runtime ALIAS plato_runtime)

target_include_directories(plato_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_runtime PUBLIC plato::core plato::platform)

plato_set_compile_options(plato_runtime)
