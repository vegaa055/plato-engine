// CPU profiling zones, recorded by Tracy when the build enables it.
//
//   void Renderer::draw() {
//       PLATO_PROFILE_ZONE("Renderer::draw");   // timed until the end of the scope
//       ...
//   }
//   PLATO_PROFILE_FRAME();                     // once per frame, in the main loop
//   PLATO_PROFILE_PLOT("GPU frame (ms)", ms);  // a value over time
//   PLATO_PROFILE_ZONE_DYNAMIC(system.name.c_str());  // a name known only at run time
//
// Configure with -DPLATO_ENABLE_TRACY=ON (the relwithdebinfo preset does) and connect
// the Tracy profiler (same version as the client, v0.15.0). The client records only
// while a profiler is connected, and listens on localhost only. Without Tracy every
// macro compiles to nothing.
#pragma once

#if defined(PLATO_TRACY)
#include <tracy/Tracy.hpp>

#define PLATO_PROFILE_ZONE(name) ZoneScopedN(name)
// Tracy copies the name when the zone starts, so a temporary string is fine.
#define PLATO_PROFILE_ZONE_DYNAMIC(name) ZoneTransientN(plato_profile_zone_, name, true)
#define PLATO_PROFILE_FRAME() FrameMark
#define PLATO_PROFILE_PLOT(name, value) TracyPlot(name, value)
#define PLATO_PROFILE_THREAD_NAME(name) tracy::SetThreadName(name)
#else
#define PLATO_PROFILE_ZONE(name) static_cast<void>(0)
#define PLATO_PROFILE_ZONE_DYNAMIC(name) static_cast<void>(0)
#define PLATO_PROFILE_FRAME() static_cast<void>(0)
#define PLATO_PROFILE_PLOT(name, value) static_cast<void>(0)
#define PLATO_PROFILE_THREAD_NAME(name) static_cast<void>(0)
#endif

namespace plato {

/// Whether this build records profiling zones.
#if defined(PLATO_TRACY)
inline constexpr bool profiler_enabled = true;
#else
inline constexpr bool profiler_enabled = false;
#endif

} // namespace plato
