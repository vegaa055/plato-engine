# plato::render: draws frames on top of plato::rhi. Phase 1.1: clear the screen.

add_library(plato_render
    src/renderer.cpp
)
add_library(plato::render ALIAS plato_render)

target_include_directories(plato_render PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_render PUBLIC plato::core plato::platform plato::rhi)

plato_set_compile_options(plato_render)
