# plato::cook: the asset cooker. glTF import (fastgltf, private), and cooking
# plato.ImportedMesh definitions into .pmesh files (geometry's format), skipping what is
# up to date. Development-time only: the plato-cook tool and programs that cook stale
# files themselves link it; programs that load cooked files need only geometry.
# See ADR 0018.

add_library(plato_cook
    src/cook.cpp
    src/gltf_import.cpp
)
add_library(plato::cook ALIAS plato_cook)

target_include_directories(plato_cook PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_cook
    PUBLIC plato::core plato::geometry plato::assets
    PRIVATE fastgltf::fastgltf
)

plato_set_compile_options(plato_cook)
if(MSVC)
    # fastgltf calls std::exchange(uint8_t&, int). The warning points into the standard
    # library, where marking fastgltf's headers as SYSTEM does not silence it.
    set_source_files_properties(src/gltf_import.cpp PROPERTIES COMPILE_OPTIONS /wd4242)
endif()
