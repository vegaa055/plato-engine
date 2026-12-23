cmake_minimum_required(VERSION 3.28)

project(PlatoEngine
    VERSION 0.1.0
    DESCRIPTION "Simulation-first engine for space and sci-fi environments"
    LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Options
# ---------------------------------------------------------------------------
option(PLATO_BUILD_TESTS            "Build unit tests"                         ${PROJECT_IS_TOP_LEVEL})
option(PLATO_BUILD_APPS             "Build applications (sandbox, simrun)"     ${PROJECT_IS_TOP_LEVEL})
option(PLATO_WARNINGS_AS_ERRORS     "Treat compiler warnings as errors"        ON)
option(PLATO_ENABLE_ASSERTS         "Enable PLATO_ASSERT in all configs"       OFF)
option(PLATO_ENABLE_TRACY          "Build with the Tracy profiler client"     OFF)

# ---------------------------------------------------------------------------
# Global settings
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)   # for clang-tidy / clangd
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)     # no C++20 modules yet; skip the dependency scan

if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

# Put all executables and DLLs next to each other so apps find their libraries.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${PROJECT_BINARY_DIR}/lib)

list(APPEND CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake)
include(PlatoCompilerOptions)
include(PlatoDependencies)
include(PlatoAstronomy)
include(PlatoTextures)
include(PlatoShaders)

# Source assets (assets/), copied to <build>/bin/assets, where apps look for them.
# <build>/bin/assets.source names the source folder: with hot reload, apps read (and
# watch) the sources instead, so edits are seen without a rebuild (see
# assets::find_asset_root).
file(WRITE ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets.source "${PROJECT_SOURCE_DIR}/assets\n")
add_custom_target(plato_copy_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            ${PROJECT_SOURCE_DIR}/assets ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets
    COMMENT "Copying assets"
    VERBATIM)

# ---------------------------------------------------------------------------
# Targets
# ---------------------------------------------------------------------------
add_subdirectory(engine)

if(PLATO_BUILD_APPS)
    add_subdirectory(apps)
endif()

if(PLATO_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
