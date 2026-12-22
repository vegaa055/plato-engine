# plato::astro: the real sky's data. Time scales (UTC, TDB), and the Sun, Moon and planets
# on a date, from JPL's ephemeris through NASA's CSPICE, which only this module links
# (ADR 0037). Needs no window or GPU.

add_library(plato_astro
    src/ephemeris.cpp
    src/ephemeris_components.cpp
    src/time_scales.cpp
)
add_library(plato::astro ALIAS plato_astro)

target_include_directories(plato_astro PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_astro
    PUBLIC  plato::core plato::reflect plato::ecs plato::sim
    PRIVATE plato_cspice)

plato_set_compile_options(plato_astro)
if(NOT MSVC)
    target_compile_options(plato_astro PRIVATE -ffp-contract=off) # as plato::sim (ADR 0021)
endif()
