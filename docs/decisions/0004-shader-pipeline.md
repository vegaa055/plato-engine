# 0004: Shader pipeline

- **Status:** accepted
- **Date:** 2026-12-15

## Context

Phase 1.3 needs shaders compiled to SPIR-V at build time, pipeline layouts that never
drift from the shaders, and edits that show up without restarting. The Vulkan SDK
(1.4.363) ships both `slangc` and `glslc`.

## Decisions

1. **Slang, not GLSL.** Slang has real modules (`import noise;`), generics and
   interfaces, so shared code stays tidy as the engine grows. It is hosted by Khronos
   and ships with the SDK. GLSL has more examples online and a more mature compiler, but
   no module system: shared code would mean `#include` files and macros.

2. **Build-time compilation with dependency tracking.** `plato_add_shaders()`
   (`cmake/PlatoShaders.cmake`) runs `slangc` once per source file. That gives one
   `.spv` per file, holding all of its entry points under their own names (`vs_main`,
   `fs_main`), with `-fvk-use-entrypoint-name`. `slangc -depfile` feeds Ninja, so
   editing an imported module rebuilds every shader that imports it. Flags: SPIR-V 1.6
   (Vulkan 1.3), column-major matrices to match GLM, warnings as errors.

3. **Layouts come from the SPIR-V (SPIRV-Reflect).** `rhi::reflect_spirv` reads entry
   points, the push-constant block (with member offsets), descriptor bindings and vertex
   inputs. `GraphicsPipeline` merges what its stages use and builds the descriptor set
   layouts and push-constant range from that. C++ structs that feed a shader are checked
   against the reflection: `BackgroundConstants` must equal the shader's block, byte for
   byte. A mismatch fails at load or reload time with both sizes in the message, instead
   of showing garbage on screen. SPIRV-Reflect is always built from source (pinned to
   the SDK tag), because the vcpkg port exports different target names.

4. **Hot reload re-runs the build's exact command.** The build writes a manifest next to
   the shaders: the compiler, its arguments, include folders and each shader's source.
   `render::ShaderLibrary` reads it, watches every file each shader depends on (from the
   depfiles), and recompiles on a worker thread when one settles.
   - Success replaces the module in place, so pointers to it stay valid. Pipelines that
     use it are rebuilt, and the old pipeline is retired through the deletion queue.
   - A compile error, or a layout the C++ side no longer matches, is logged and the old
     shader keeps drawing.
   - Recompiled SPIR-V goes to `shaders/hot/`, never over the build's output: Ninja's
     depfiles stay correct, and the build stays the only authority over what ships.
   - At startup, shaders older than their sources are recompiled at once. Otherwise an
     edit made before running, or during startup, would be missed until the next save.
   - Without a manifest or compiler (a shipped build), hot reload is off and nothing is
     watched.

5. **A polling file watcher in core, with precise timestamps.** Four polls a second over
   a handful of files costs nothing measurable. A change is reported once the file has
   held still for one poll, so a half-written save is never compiled. The watcher does
   not use `std::filesystem::last_write_time`: with MinGW's libstdc++ it has one-second
   resolution, and a second save within the same second went unnoticed (found by the
   hot-reload test). `FileStamp` reads the native 100 ns time plus the file size
   instead. A native change-notification library (efsw) can replace the polling if
   asset counts ever make it slow.

6. **`shaderDrawParameters` is required.** Slang lowers `SV_VertexID` to
   `VertexIndex - BaseVertex`, which needs the Vulkan 1.1 draw-parameters feature.
   Every Vulkan 1.3 GPU has it.

7. **The first shader is a procedural starfield.** (Its parallax layers were replaced by
   a sky at infinity in Phase 1.4: see ADR 0005, decision 7.) It is one fullscreen triangle with
   three parallax star layers and a faint fbm nebula. It exercises every part of the
   pipeline (an imported module, push constants checked by reflection, a pipeline
   rebuilt on reload) and gives the sandbox's drifting ship a frame of reference. The
   CPU turns the double-precision camera position into per-layer offsets wrapped into
   [0, 256) cells, and the patterns repeat every 256 cells. So the GPU only ever sees
   small floats, however far the camera goes: the engine's precision rule, in
   miniature.

## Results

- **Startup:** loading the shader and building the background pipeline takes 0.15 s the
  first time, then about 2 ms once the driver has cached the pipeline.
- **Reload:** about 0.3 s from save to swap: 0.27 s compiling, plus one or two 0.25 s
  polls.
- **Live test:** a script edited shaders while the sandbox ran, under validation with
  synchronization checks.
  - A normal edit, a syntax error, its fix, an edit to an imported module, and a
    push-constant mismatch each did what decision 4 describes.
  - Validation reported 0 errors.
