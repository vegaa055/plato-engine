add_executable(plato_sandbox main.cpp scene.cpp)
set_target_properties(plato_sandbox PROPERTIES OUTPUT_NAME sandbox)
target_link_libraries(plato_sandbox PRIVATE plato::core plato::platform plato::runtime plato::ecs plato::render plato::ui)
plato_set_compile_options(plato_sandbox)
