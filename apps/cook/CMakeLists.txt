# plato-cook: cooks source assets into what programs load (see main.cpp, ADR 0018).
add_executable(plato_cook_tool main.cpp)
set_target_properties(plato_cook_tool PROPERTIES OUTPUT_NAME plato-cook)
target_link_libraries(plato_cook_tool PRIVATE plato::core plato::platform plato::assets
                                              plato::geometry plato::texture plato::cook plato::reflect)
plato_set_compile_options(plato_cook_tool)
if(MINGW)
    # It runs during the build, from whatever shell started it: with the C++ runtime
    # linked in, an older libstdc++ earlier on PATH (Git for Windows puts one there)
    # cannot stop it loading.
    target_link_options(plato_cook_tool PRIVATE -static)
endif()

# Every build cooks the source assets into <bin>/cooked. Cheap when nothing changed: the
# tool only hashes the sources and compares keys.
add_custom_target(plato_cook_assets ALL
    COMMAND plato_cook_tool --quiet --root ${PROJECT_SOURCE_DIR}/assets
            --out ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/cooked
    COMMENT "Cooking assets"
    VERBATIM)
add_dependencies(plato_cook_assets plato_cook_tool)
