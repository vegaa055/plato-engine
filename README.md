# Plato Engine

A simulation-first C++ engine for space and sci-fi environments: Newtonian and N-body
physics at the core, with rendering as an observer of the simulation.

> *The simulation is the Form; the rendered image is the shadow on the cave wall.*

- [Architecture](docs/ARCHITECTURE.md): design rules, module layout, data model
- [Roadmap](docs/ROADMAP.md): phases and milestones
- [Decisions](docs/decisions/): architecture decision records

## Building

Requirements: CMake ≥ 3.28, Ninja, and a C++23 compiler (GCC 14+, Clang 18+ or MSVC 17.10+).
Dependencies (GLM, SDL3, Vulkan-Headers, volk, vk-bootstrap, VMA, SPIRV-Reflect, doctest) are downloaded
automatically on first configure, which takes a few minutes because SDL3 is built from source.
If `VCPKG_ROOT` is set, you can use the `vcpkg-*` presets instead.

Running needs a GPU and driver with Vulkan 1.3. Install the
[Vulkan SDK](https://vulkan.lunarg.com) for two things: the validation layers, which Debug
builds turn on, and the Slang shader compiler (`slangc`), which the build uses to compile
shaders to SPIR-V. Without the SDK everything still builds (Vulkan is loaded at run time), but
shaders are skipped with a warning and the renderer falls back to a plain clear colour.

On Linux, SDL needs the usual windowing development packages for real windows
(`libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxkbcommon-dev
libwayland-dev wayland-protocols libdecor-0-dev`); without them it still builds, headless.

```powershell
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

Executables are written to `build/<preset>/bin/`, compiled shaders to `build/<preset>/bin/shaders/`.

### Shader hot reload

Shaders are written in [Slang](https://shader-slang.org) (`engine/render/shaders/`, shared
modules in `shaders/lib/`). While the sandbox runs, edit one and save: it is recompiled in the
background with the build's own command and swapped in within a second. A compile error is
logged with the compiler's message and the previous shader keeps drawing. Recompiled shaders
go to `bin/shaders/hot/`; the next build brings `bin/shaders/` up to date.

### Sandbox controls

| Input | Does |
|---|---|
| Hold right mouse | Fly the camera: mouse looks, WASD moves, Q/E down/up, Shift faster, wheel changes speed |
| Gamepad right stick | Look |
| WASD / left stick | Thrust the ship (when not flying the camera) |
| Space, R | Boost, reset the ship |
| F | Camera follows the ship |
| P, `.`, `[` `]` | Pause, single step, time scale |
| V, Esc | Toggle vsync, quit |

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
engine/core/   logging, asserts, Result<T>, math, SI units, IDs, file I/O, file watcher,
               allocators (arena, pool), containers (SlotMap, RingBuffer, TripleBuffer)
engine/platform/  SDL3 layer: window, events, input state, input actions, running processes
engine/runtime/   main loop: fixed-step simulation, interpolated render, headless mode
engine/rhi/       thin Vulkan layer: device, GPU choice, validation, swapchain, debug names,
                  GPU timeline, deferred deletion, shader modules with SPIR-V reflection,
                  pipelines whose layouts come from reflection, buffers and images (VMA),
                  staging uploads
engine/render/    renderer: frames in flight, swapchain rebuilds, shader library (hot reload),
                  meshes, reverse-Z depth, camera and free-fly controller, procedural sky
engine/render/shaders/  Slang shaders (compiled at build time; lib/ holds shared modules)
apps/sandbox/  interactive test-bed: `sandbox`, `sandbox --headless [--realtime]`,
               `--ticks N` / `--frames N` stop after N ticks / frames,
               `--gpu N|NAME|integrated`, `--[no-]validation`, `--no-sync-validation`,
               `--no-vsync`, `--frames-in-flight N`, `--resize-stress`, `--no-hot-reload`
tests/         unit tests (doctest); tests/shaders/ holds shaders the tests reflect
docs/          architecture, roadmap, decisions
```
