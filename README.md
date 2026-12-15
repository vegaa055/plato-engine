# Plato Engine

A simulation-first C++ engine for space and sci-fi environments: Newtonian and N-body
physics at the core, with rendering as an observer of the simulation.

> *The simulation is the Form; the rendered image is the shadow on the cave wall.*

- [Architecture](docs/ARCHITECTURE.md): design rules, module layout, data model
- [Roadmap](docs/ROADMAP.md): phases and milestones
- [Decisions](docs/decisions/): architecture decision records

## Building

Requirements: CMake ≥ 3.28, Ninja, and a C++23 compiler (GCC 14+, Clang 18+ or MSVC 17.10+).
Dependencies (GLM, SDL3, Vulkan-Headers, volk, vk-bootstrap, VMA, doctest) are downloaded
automatically on first configure, which takes a few minutes because SDL3 is built from source.
If `VCPKG_ROOT` is set, you can use the `vcpkg-*` presets instead.

Building needs no Vulkan SDK: Vulkan is loaded at run time. Running needs a GPU and driver with
Vulkan 1.3. Install the [Vulkan SDK](https://vulkan.lunarg.com) to get the validation layers,
which Debug builds turn on.

On Linux, SDL needs the usual windowing development packages for real windows
(`libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxkbcommon-dev
libwayland-dev wayland-protocols libdecor-0-dev`); without them it still builds, headless.

```powershell
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

Executables are written to `build/<preset>/bin/`.

| Preset | Use |
|---|---|
| `debug` | Day-to-day development; asserts on |
| `relwithdebinfo` | Profiling |
| `release` | Shipping builds |
| `vcpkg-debug`, `vcpkg-release` | Same, using vcpkg packages |

## Formatting

```powershell
uvx --from clang-format==18.1.8 clang-format -i (Get-ChildItem engine,apps,tests -Recurse -Include *.hpp,*.cpp).FullName
```

## Layout

```
engine/core/   logging, asserts, Result<T>, math, SI units, IDs, file I/O,
               allocators (arena, pool), containers (SlotMap, RingBuffer, TripleBuffer)
engine/platform/  SDL3 layer: window, events, input state, input actions
engine/runtime/   main loop: fixed-step simulation, interpolated render, headless mode
engine/rhi/       thin Vulkan layer: device, GPU choice, validation, swapchain, debug names,
                  GPU timeline, deferred deletion
engine/render/    renderer: frames in flight, swapchain rebuilds (draws a clear colour so far)
apps/sandbox/  interactive test-bed: `sandbox`, `sandbox --headless [--realtime]`,
               `--ticks N` / `--frames N` stop after N ticks / frames,
               `--gpu N|NAME|integrated`, `--[no-]validation`, `--no-sync-validation`,
               `--no-vsync`, `--frames-in-flight N`, `--resize-stress`
tests/         unit tests (doctest)
docs/          architecture, roadmap, decisions
```
