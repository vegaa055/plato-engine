# plato::platform: OS layer (SDL3). Windows, events, input and input actions.
# SDL3 is a PRIVATE dependency: nothing above this layer includes SDL headers.

add_library(plato_platform
    src/actions.cpp
    src/input.cpp
    src/os.cpp
    src/platform.cpp
    src/window.cpp
)
add_library(plato::platform ALIAS plato_platform)

target_include_directories(plato_platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_platform
    PUBLIC  plato::core
    PRIVATE SDL3::SDL3
)

plato_set_compile_options(plato_platform)
