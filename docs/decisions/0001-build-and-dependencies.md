# 0001: Build system, language standard and dependencies

- **Status:** accepted
- **Date:** 2026-12-15

## Context

The engine has to build on Windows (MSVC and MinGW GCC) and Linux (GCC, Clang),
on machines with or without a package manager installed. The first development
machine has GCC 16 (WinLibs MinGW), CMake 4.3 and Ninja, with no MSVC and no vcpkg.

## Decisions

1. **CMake ≥ 3.28 with presets and Ninja.** `debug`, `relwithdebinfo` and `release` presets
   for everyday use, plus `vcpkg-debug`/`vcpkg-release`, which are only offered when `VCPKG_ROOT` is set.

2. **Dependencies: `find_package` first, FetchContent second.** Every dependency in
   `cmake/PlatoDependencies.cmake` is declared with `FIND_PACKAGE_ARGS`. With the vcpkg
   toolchain (or system packages) those packages are used. Otherwise the pinned source
   release is downloaded. Target names are identical either way. `vcpkg.json` lists the same set.
   This keeps a fresh clone building with nothing but a compiler and CMake. Heavier
   dependencies later on (SDL3, Jolt, Slang) may make vcpkg the better default. If they do,
   revisit this decision.

3. **C++23.** `std::expected` and `std::format` are used by core. Supported by GCC 14+,
   Clang 19+ (libstdc++ hides `std::expected` from 18) and MSVC 17.10+. C++20 modules are
   not used, and dependency scanning is turned off (`CMAKE_CXX_SCAN_FOR_MODULES OFF`).

4. **64-bit only.** `static_assert(sizeof(usize) == 8)` in `types.hpp`.

5. **Strict warnings as errors on engine code only.** Third-party targets are marked `SYSTEM`
   so their headers never trip our flags. `-Wdouble-promotion` and `GLM_FORCE_EXPLICIT_CTOR`
   enforce the precision rule (no silent float↔double mixing).

6. **`plato::core` depends only on the standard library and GLM.** That is why logging is a
   small in-house logger rather than spdlog.

7. **Tests use doctest**, which is header-only and compiles fast.

8. **Formatting is pinned to clang-format 18.1.8** (from PyPI, so it runs anywhere with `uvx`
   or `pipx`), and CI checks it.
