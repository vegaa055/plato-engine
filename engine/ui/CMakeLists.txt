# plato::ui: Dear ImGui on the platform layer and renderer (debug UI, stats panels, the
# inspector generated from reflection). Above render: render knows only the Overlay interface.

add_library(plato_ui
    src/debug_ui.cpp
    src/inspector.cpp
    src/stats.cpp
    src/value_editor.cpp
)
add_library(plato::ui ALIAS plato_ui)

target_include_directories(plato_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_ui
    # ImGui and ImPlot are public: apps build their own windows and graphs with them.
    PUBLIC  plato::core plato::ecs plato::render imgui::imgui implot::implot
    PRIVATE plato::platform SDL3::SDL3
)

plato_set_compile_options(plato_ui)
