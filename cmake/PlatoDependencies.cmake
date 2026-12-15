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
