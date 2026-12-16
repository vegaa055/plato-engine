# plato::reflect: the run-time type registry, and JSON and binary serialization built
# on glaze. Depends on plato::core only.

add_library(plato_reflect
    src/binary.cpp
    src/json.cpp
    src/registry.cpp
)
add_library(plato::reflect ALIAS plato_reflect)

target_include_directories(plato_reflect PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_reflect PUBLIC plato::core glaze::glaze)

plato_set_compile_options(plato_reflect)
