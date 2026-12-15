// Platform and compiler detection, plus a few low-level helpers.
#pragma once

// --- Operating system -------------------------------------------------------
#if defined(_WIN32)
#define PLATO_PLATFORM_WINDOWS 1
#elif defined(__linux__)
#define PLATO_PLATFORM_LINUX 1
#elif defined(__APPLE__)
#define PLATO_PLATFORM_MACOS 1
#else
#error "Plato Engine: unsupported platform"
#endif

// --- Compiler ---------------------------------------------------------------
#if defined(_MSC_VER) && !defined(__clang__)
#define PLATO_COMPILER_MSVC 1
#elif defined(__clang__)
#define PLATO_COMPILER_CLANG 1
#elif defined(__GNUC__)
#define PLATO_COMPILER_GCC 1
#endif

// --- Debug break ------------------------------------------------------------
#if defined(PLATO_COMPILER_MSVC)
#define PLATO_DEBUG_BREAK() __debugbreak()
#elif defined(PLATO_COMPILER_CLANG)
#define PLATO_DEBUG_BREAK() __builtin_debugtrap()
#elif defined(__x86_64__) || defined(__i386__)
#define PLATO_DEBUG_BREAK() __asm__ volatile("int3")
#else
#include <csignal>
#define PLATO_DEBUG_BREAK() std::raise(SIGTRAP)
#endif

// --- Inlining ---------------------------------------------------------------
#if defined(PLATO_COMPILER_MSVC)
#define PLATO_FORCE_INLINE __forceinline
#else
#define PLATO_FORCE_INLINE inline __attribute__((always_inline))
#endif

namespace plato {

/// True when a debugger is attached to this process.
[[nodiscard]] bool is_debugger_attached() noexcept;

} // namespace plato
