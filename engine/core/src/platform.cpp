#include <plato/core/platform.hpp>

#if defined(PLATO_PLATFORM_WINDOWS)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(PLATO_PLATFORM_LINUX)
#include <fstream>
#include <string>
#include <string_view>
#elif defined(PLATO_PLATFORM_MACOS)
#include <sys/sysctl.h>
#include <unistd.h>
#endif

namespace plato {

bool is_debugger_attached() noexcept {
#if defined(PLATO_PLATFORM_WINDOWS)
    return IsDebuggerPresent() != 0;
#elif defined(PLATO_PLATFORM_LINUX)
    // /proc/self/status has a line "TracerPid:\t<pid>"; non-zero means traced.
    try {
        std::ifstream status("/proc/self/status");
        std::string line;
        while (std::getline(status, line)) {
            constexpr std::string_view key = "TracerPid:";
            if (line.starts_with(key)) {
                return line.find_first_not_of(" \t0", key.size()) != std::string::npos;
            }
        }
    } catch (...) {
        return false;
    }
    return false;
#elif defined(PLATO_PLATFORM_MACOS)
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
    struct kinfo_proc info {};
    size_t size = sizeof(info);
    if (sysctl(mib, 4, &info, &size, nullptr, 0) != 0) {
        return false;
    }
    return (info.kp_proc.p_flag & P_TRACED) != 0;
#endif
}

} // namespace plato
