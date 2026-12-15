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
