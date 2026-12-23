# plato::texture: pictures for surfaces, as definitions and as cooked files (KTX2, compressed by
# Basis Universal). Reads those into what a GPU takes, without needing one; plato::cook
# makes them, plato::render draws with them. See ADR 0044.

add_library(plato_texture
    src/texture.cpp
    src/texture_file.cpp
)
add_library(plato::texture ALIAS plato_texture)

target_include_directories(plato_texture PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_texture PUBLIC plato::core plato::reflect
                                    PRIVATE plato_basisu_transcoder)

plato_set_compile_options(plato_texture)
