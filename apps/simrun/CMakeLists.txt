# simrun: runs a scenario without a window and writes what it records as CSV (see
# main.cpp, ADR 0025).
add_executable(plato_simrun main.cpp)
set_target_properties(plato_simrun PROPERTIES OUTPUT_NAME simrun)
target_link_libraries(plato_simrun PRIVATE plato::core plato::platform plato::assets
                                           plato::reflect plato::ecs plato::sim plato::astro)
plato_set_compile_options(plato_simrun)
# Prefabs (body.earth and the rest) come from <bin>/assets when the sources are not there.
add_dependencies(plato_simrun plato_copy_assets)
