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

# --- meshoptimizer: vertex cache, overdraw and fetch order; simplification; codecs --
# Small and dependency-free. plato::geometry links it privately: optimising meshes and
# decoding cooked .pmesh files (its vertex and index codecs). See ADR 0018.
set(MESHOPT_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_DEMO        OFF CACHE BOOL "" FORCE)
set(MESHOPT_BUILD_GLTFPACK    OFF CACHE BOOL "" FORCE)
set(MESHOPT_INSTALL           OFF CACHE BOOL "" FORCE)
FetchContent_Declare(meshoptimizer
    GIT_REPOSITORY https://github.com/zeux/meshoptimizer.git
    GIT_TAG        v1.3
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS CONFIG
)
FetchContent_MakeAvailable(meshoptimizer)
if(NOT TARGET meshoptimizer::meshoptimizer)
    add_library(meshoptimizer::meshoptimizer ALIAS meshoptimizer)
endif()

# --- fastgltf: glTF 2.0 import ---------------------------------------------------
# Reads .gltf and .glb. Only plato::cook links it: shipped programs read cooked
# meshes. See ADR 0018.
#
# fastgltf needs simdjson (parsing) and simdutf (base64). Left alone it downloads them
# with CMake's file(DOWNLOAD), whose TLS check fails on machines where git's succeeds,
# so they are fetched here with git like everything else, at the versions fastgltf
# 1.0.2 pins, and handed to it as targets.
FetchContent_Declare(simdjson
    GIT_REPOSITORY https://github.com/simdjson/simdjson.git
    GIT_TAG        v5.3.0
    GIT_SHALLOW    TRUE
    SYSTEM
    SOURCE_SUBDIR  no-cmake # only the single-header amalgamation is built, below
    FIND_PACKAGE_ARGS 5.0 CONFIG
)
FetchContent_MakeAvailable(simdjson)
if(NOT TARGET simdjson::simdjson)
    add_library(plato_simdjson STATIC ${simdjson_SOURCE_DIR}/singleheader/simdjson.cpp)
    target_include_directories(plato_simdjson SYSTEM PUBLIC ${simdjson_SOURCE_DIR}/singleheader)
    target_compile_features(plato_simdjson PUBLIC cxx_std_17)
    add_library(simdjson::simdjson ALIAS plato_simdjson)
endif()

set(SIMDUTF_TESTS      OFF CACHE BOOL "" FORCE)
set(SIMDUTF_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(SIMDUTF_TOOLS      OFF CACHE BOOL "" FORCE)
set(SIMDUTF_ICONV      OFF CACHE BOOL "" FORCE)
FetchContent_Declare(simdutf
    GIT_REPOSITORY https://github.com/simdutf/simdutf.git
    GIT_TAG        v9.3.3
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS 9.0 CONFIG
)
FetchContent_MakeAvailable(simdutf)
if(NOT TARGET simdutf::simdutf)
    add_library(simdutf::simdutf ALIAS simdutf)
endif()

# MinGW GCC assumes 32-byte stack alignment for AVX values it spills, which Windows does
# not give (GCC bug 54412): the AVX2 and AVX-512 kernels these two pick at run time crash
# there. On MinGW they use their SSE4.2 kernels instead, still several GB/s.
if(MINGW)
    if(TARGET plato_simdjson)
        target_compile_definitions(plato_simdjson PUBLIC
            SIMDJSON_IMPLEMENTATION_HASWELL=0 SIMDJSON_IMPLEMENTATION_ICELAKE=0)
    endif()
    if(TARGET simdutf)
        target_compile_definitions(simdutf PUBLIC
            SIMDUTF_IMPLEMENTATION_HASWELL=0 SIMDUTF_IMPLEMENTATION_ICELAKE=0)
    endif()
endif()

set(FASTGLTF_DOWNLOAD_SIMDJSON   OFF CACHE BOOL "" FORCE)
set(FASTGLTF_DOWNLOAD_SIMDUTF    OFF CACHE BOOL "" FORCE)
set(FASTGLTF_ENABLE_TESTS        OFF CACHE BOOL "" FORCE)
set(FASTGLTF_ENABLE_EXAMPLES     OFF CACHE BOOL "" FORCE)
set(FASTGLTF_ENABLE_DOCS         OFF CACHE BOOL "" FORCE)
set(FASTGLTF_ENABLE_INSTALL      OFF CACHE BOOL "" FORCE)
FetchContent_Declare(fastgltf
    GIT_REPOSITORY https://github.com/spnda/fastgltf.git
    GIT_TAG        v1.0.2
    GIT_SHALLOW    TRUE
    SYSTEM
    FIND_PACKAGE_ARGS CONFIG
)
FetchContent_MakeAvailable(fastgltf)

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

# --- ImPlot: graphs in Dear ImGui -------------------------------------------
# No CMake build either, so the target is defined here, against the same ImGui.
FetchContent_Declare(implot
    GIT_REPOSITORY https://github.com/epezent/implot.git
    GIT_TAG        v1.1
    GIT_SHALLOW    TRUE
    SYSTEM
)
FetchContent_MakeAvailable(implot)
add_library(plato_implot STATIC
    ${implot_SOURCE_DIR}/implot.cpp
    ${implot_SOURCE_DIR}/implot_items.cpp
)
add_library(implot::implot ALIAS plato_implot)
target_include_directories(plato_implot SYSTEM PUBLIC ${implot_SOURCE_DIR})
target_link_libraries(plato_implot PUBLIC imgui::imgui)
target_compile_features(plato_implot PUBLIC cxx_std_17)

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

# --- Jolt Physics: rigid bodies and collision ---------------------------------------
# Double precision positions (JPH_DOUBLE_PRECISION), and the same results on every
# platform and compiler (JPH_CROSS_PLATFORM_DETERMINISTIC: no fused multiply-adds, no
# fast math). Jolt hands its defines and its -m flags (-mavx2 and so on) to whatever
# links it, so only plato::physics links it, privately, and no public header of ours
# includes Jolt: every file that sees Jolt sees the same defines (ADR 0026).
#
# The static MSVC runtime is Jolt's default and would not link with ours. Jolt builds
# without RTTI by default, but our classes derive from its (the job adapter, later
# contact listeners), and with RTTI on they need its classes' type info, which only
# Jolt's library holds: Linux linkers refuse them without it. MinGW's GCC cannot align
# the stack for 256-bit AVX values (double precision's vectors), so there Jolt keeps to
# SSE4.2, without F16C, whose flag turns AVX on. Determinism makes that a matter of
# speed only. Its GPU compute, debug renderer, profiler, object streams, install rules
# and warnings-as-errors are off.
set(DOUBLE_PRECISION                   ON  CACHE BOOL "" FORCE)
set(CROSS_PLATFORM_DETERMINISTIC       ON  CACHE BOOL "" FORCE)
set(CPP_RTTI_ENABLED                   ON  CACHE BOOL "" FORCE)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY    OFF CACHE BOOL "" FORCE)
set(INTERPROCEDURAL_OPTIMIZATION       OFF CACHE BOOL "" FORCE)
set(GENERATE_DEBUG_SYMBOLS             OFF CACHE BOOL "" FORCE)
set(FLOATING_POINT_EXCEPTIONS_ENABLED  OFF CACHE BOOL "" FORCE)
set(ENABLE_ALL_WARNINGS                OFF CACHE BOOL "" FORCE)
set(ENABLE_OBJECT_STREAM               OFF CACHE BOOL "" FORCE)
set(ENABLE_INSTALL                     OFF CACHE BOOL "" FORCE)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
set(PROFILER_IN_DEBUG_AND_RELEASE      OFF CACHE BOOL "" FORCE)
set(JPH_BUILD_SHARED_LIBS              OFF CACHE BOOL "" FORCE)
set(JPH_USE_DX12                       OFF CACHE BOOL "" FORCE)
set(JPH_USE_VK                         OFF CACHE BOOL "" FORCE)
set(JPH_USE_MTL                        OFF CACHE BOOL "" FORCE)
set(JPH_USE_CPU_COMPUTE                OFF CACHE BOOL "" FORCE)
if(MINGW)
    set(USE_AVX  OFF CACHE BOOL "" FORCE)
    set(USE_AVX2 OFF CACHE BOOL "" FORCE)
    set(USE_F16C OFF CACHE BOOL "" FORCE) # GCC's -mf16c turns on AVX too
endif()
FetchContent_Declare(JoltPhysics
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG        v5.7.0
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  Build
    SYSTEM
)
FetchContent_MakeAvailable(JoltPhysics)
