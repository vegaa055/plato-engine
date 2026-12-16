# plato::assets: definition files found by "$id", loaded in the background through
# plato::reflect, shared through counted handles, and reloaded when they change.

find_package(Threads REQUIRED)

add_library(plato_assets
    src/asset_registry.cpp
)
add_library(plato::assets ALIAS plato_assets)

target_include_directories(plato_assets PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(plato_assets PUBLIC plato::core plato::reflect PRIVATE Threads::Threads)

plato_set_compile_options(plato_assets)
