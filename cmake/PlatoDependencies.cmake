# Third-party dependencies.
#
# Each dependency is resolved with find_package() first: with the vcpkg toolchain
# (the vcpkg-* presets) or system packages, those are used. Otherwise CMake
# downloads the pinned source release with FetchContent. Either way, targets
# have the same names, so the rest of the build does not care.
#
# See docs/decisions/0001-build-and-dependencies.md.

include(FetchContent)

# SYSTEM on each declaration marks third-party headers as system headers,
# so our strict warning flags never fire on code we don't own.
set(FETCHCONTENT_QUIET ON)

# --- GLM: math -------------------------------------------------------------
set(GLM_BUILD_TESTS   OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_INSTALL OFF CACHE BOOL "" FORCE)
set(GLM_BUILD_LIBRARY OFF CACHE BOOL "" FORCE)   # header-only
FetchContent_Declare(glm
    GIT_REPOSITORY https://github.com/g-truc/glm.git
    GIT_TAG        1.0.3
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS CONFIG
)
FetchContent_MakeAvailable(glm)

# --- SDL3: windows, input, OS events ---------------------------------------
# Built as a static library, so apps don't need an SDL DLL next to them.
set(SDL_SHARED        OFF CACHE BOOL "" FORCE)
set(SDL_STATIC        ON  CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY  OFF CACHE BOOL "" FORCE)
set(SDL_TESTS         OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES      OFF CACHE BOOL "" FORCE)
set(SDL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG        release-3.4.22
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS CONFIG
)
FetchContent_MakeAvailable(SDL3)

# --- Vulkan -------------------------------------------------------------------
# Building needs no Vulkan SDK: headers are fetched, and volk loads the Vulkan
# loader (vulkan-1.dll / libvulkan.so.1) at run time instead of linking to it.
# The SDK is only needed to run with validation layers (and, from Phase 1.3, for
# the shader compiler). All four are pinned to the same Vulkan header version.
FetchContent_Declare(VulkanHeaders
    GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
    GIT_TAG        vulkan-sdk-1.4.363.0
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS CONFIG
)
FetchContent_MakeAvailable(VulkanHeaders)

# volk: Vulkan function loader. Built with VK_NO_PROTOTYPES, so nothing links
# vulkan-1 directly.
set(VOLK_PULL_IN_VULKAN ON  CACHE BOOL "" FORCE)
set(VOLK_INSTALL        OFF CACHE BOOL "" FORCE)
FetchContent_Declare(volk
    GIT_REPOSITORY https://github.com/zeux/volk.git
    GIT_TAG        vulkan-sdk-1.4.363.0
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS CONFIG
)
FetchContent_MakeAvailable(volk)

# vk-bootstrap: instance, device and swapchain setup.
set(VK_BOOTSTRAP_TEST          OFF CACHE BOOL "" FORCE)
set(VK_BOOTSTRAP_INSTALL       OFF CACHE BOOL "" FORCE)
set(VK_BOOTSTRAP_WERROR        OFF CACHE BOOL "" FORCE)
FetchContent_Declare(vk-bootstrap
    GIT_REPOSITORY https://github.com/charles-lunarg/vk-bootstrap.git
    GIT_TAG        v1.4.363
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS CONFIG
)
FetchContent_MakeAvailable(vk-bootstrap)

# VulkanMemoryAllocator: GPU memory. Header-only; one engine file compiles it.
set(VMA_BUILD_DOCUMENTATION OFF CACHE BOOL "" FORCE)
set(VMA_BUILD_SAMPLES       OFF CACHE BOOL "" FORCE)
FetchContent_Declare(VulkanMemoryAllocator
    GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
    GIT_TAG        v3.5.0
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS CONFIG
)
FetchContent_MakeAvailable(VulkanMemoryAllocator)

# SPIRV-Reflect: reads descriptor sets, push constants and vertex inputs from
# compiled shaders, so pipeline layouts never have to be written out by hand.
# Built from source as a static library (C). Pinned to the same SDK version.
set(SPIRV_REFLECT_EXECUTABLE   OFF CACHE BOOL "" FORCE)
set(SPIRV_REFLECT_EXAMPLES     OFF CACHE BOOL "" FORCE)
set(SPIRV_REFLECT_BUILD_TESTS  OFF CACHE BOOL "" FORCE)
set(SPIRV_REFLECT_STATIC_LIB   ON  CACHE BOOL "" FORCE)
FetchContent_Declare(SPIRV-Reflect
    GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Reflect.git
    GIT_TAG        vulkan-sdk-1.4.363.0
    GIT_SHALLOW    TRUE
    SYSTEM
)
FetchContent_MakeAvailable(SPIRV-Reflect)

# --- glaze: JSON and binary (BEVE) serialization -------------------------------
# Header-only, C++23. Reflects aggregate structs at compile time; plato::reflect
# builds its run-time type registry on top.
set(glaze_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(glaze_INSTALL        OFF CACHE BOOL "" FORCE)
set(glaze_ENABLE_SSL     OFF CACHE BOOL "" FORCE)
FetchContent_Declare(glaze
    GIT_REPOSITORY https://github.com/stephenberry/glaze.git
    GIT_TAG        v9.1.0
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS 9.1 CONFIG
)
FetchContent_MakeAvailable(glaze)

# --- EnTT: entity-component storage ----------------------------------------
# Header-only. v4 needs C++20; the engine builds as C++23.
FetchContent_Declare(EnTT
    GIT_REPOSITORY https://github.com/skypjack/entt.git
    GIT_TAG        v4.0.0
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS 4.0 CONFIG
)
FetchContent_MakeAvailable(EnTT)

# --- enkiTS: job system ------------------------------------------------------
# Work-stealing task scheduler: one .cpp, built static. Only plato::core sees it
# (core/jobs.hpp hides it behind plato::JobSystem). See ADR 0011.
set(ENKITS_BUILD_C_INTERFACE OFF CACHE BOOL "" FORCE)
set(ENKITS_BUILD_EXAMPLES    OFF CACHE BOOL "" FORCE)
set(ENKITS_BUILD_SHARED      OFF CACHE BOOL "" FORCE)
set(ENKITS_INSTALL           OFF CACHE BOOL "" FORCE)
FetchContent_Declare(enkiTS
    GIT_REPOSITORY https://github.com/dougbinks/enkiTS.git
    GIT_TAG        v1.12
    GIT_SHALLOW    TRUE
    SYSTEM
)
FetchContent_MakeAvailable(enkiTS)

# --- FastNoise2: SIMD noise for voxel generation ----------------------------
# Compiled for SSE2, SSE4.1, AVX2 and AVX-512; the best the CPU has is picked at run
# time. Results can differ in the last bits between those levels (and between
# optimisation levels: fused multiply-adds), so generated data that must match across
# machines is saved, not generated again. Only plato::voxel links it. FastNoise2 brings
# FastSIMD with CPM at configure time. See ADR 0016.
set(FASTNOISE2_NOISETOOL OFF CACHE BOOL "" FORCE)
set(FASTNOISE2_TESTS     OFF CACHE BOOL "" FORCE)
set(FASTNOISE2_UTILITY   OFF CACHE BOOL "" FORCE)
FetchContent_Declare(FastNoise2
    GIT_REPOSITORY https://github.com/Auburn/FastNoise2.git
    GIT_TAG        v1.1.1
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS CONFIG
)
FetchContent_MakeAvailable(FastNoise2)
if(NOT TARGET FastNoise2::FastNoise)
    add_library(FastNoise2::FastNoise ALIAS FastNoise)
endif()

# --- Dear ImGui: debug UI and tools -----------------------------------------
# The docking branch. ImGui ships no CMake build, so the target is defined here,
# with the SDL3 and Vulkan backends compiled in. Always built from source: the
# Vulkan backend must load its functions through volk (IMGUI_IMPL_VULKAN_USE_VOLK),
# and packaged builds link the Vulkan loader directly instead.
FetchContent_Declare(imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.93.1-docking
    GIT_SHALLOW    TRUE
    SYSTEM
)
FetchContent_MakeAvailable(imgui)
add_library(plato_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp
)
add_library(imgui::imgui ALIAS plato_imgui)
target_include_directories(plato_imgui SYSTEM PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_compile_definitions(plato_imgui PUBLIC
    IMGUI_DISABLE_OBSOLETE_FUNCTIONS
    IMGUI_IMPL_VULKAN_USE_VOLK
)
target_link_libraries(plato_imgui PUBLIC SDL3::SDL3 volk::volk)
target_compile_features(plato_imgui PUBLIC cxx_std_17)

# --- Tracy: CPU profiler (optional) -----------------------------------------
# Off by default; the relwithdebinfo preset turns it on. On demand (nothing is
# recorded until the Tracy profiler connects), listening on localhost only, and
# never broadcasting its presence on the network. The profiler GUI must be the
# same version: v0.15.0.
if(PLATO_ENABLE_TRACY)
    set(TRACY_ENABLE         ON  CACHE BOOL "" FORCE)
    set(TRACY_ON_DEMAND      ON  CACHE BOOL "" FORCE)
    set(TRACY_ONLY_LOCALHOST ON  CACHE BOOL "" FORCE)
    set(TRACY_NO_BROADCAST   ON  CACHE BOOL "" FORCE)
    set(TRACY_NO_CRASH_HANDLER ON CACHE BOOL "" FORCE)
    FetchContent_Declare(tracy
        GIT_REPOSITORY https://github.com/wolfpld/tracy.git
        GIT_TAG        v0.15.0
        GIT_SHALLOW    TRUE
        SYSTEM
    )
    FetchContent_MakeAvailable(tracy)
endif()

# --- doctest: unit tests ----------------------------------------------------
if(PLATO_BUILD_TESTS)
    set(DOCTEST_WITH_TESTS  OFF CACHE BOOL "" FORCE)
    set(DOCTEST_NO_INSTALL  ON  CACHE BOOL "" FORCE)
    FetchContent_Declare(doctest
        GIT_REPOSITORY https://github.com/doctest/doctest.git
        GIT_TAG        v2.5.3
        GIT_SHALLOW    TRUE
        SYSTEM
        FIND_PACKAGE_ARGS CONFIG
    )
    FetchContent_MakeAvailable(doctest)
endif()
