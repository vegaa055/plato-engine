# 0006: Debug tooling

- **Status:** accepted
- **Date:** 2026-12-16

## Context

Phase 1.5 closes Milestone 1. It asks for a Dear ImGui overlay with frame time and GPU
memory, Tracy zones, and RenderDoc labels. Everything after this phase is profiled and
debugged with these tools, so they should cost nothing when unused and keep the module
boundaries intact.

## Decisions

1. **Dear ImGui with its official backends, built from source.** The docking branch,
   pinned to v1.93.1, with the SDL3 and Vulkan backends compiled into one static
   target. The Vulkan backend loads its functions through volk
   (`IMGUI_IMPL_VULKAN_USE_VOLK`) and uses dynamic rendering. Packaged ImGui builds
   (vcpkg) link the Vulkan loader directly, which clashes with the engine's volk setup,
   so even the vcpkg presets build it from source. The backends are well tested, and a
   custom renderer can come later if the UI ever needs the engine's own shaders.

2. **`plato::ui` sits above `render`; render knows only an `Overlay`.** The renderer
   draws `FrameView::overlay`, if any, last, in its own colour-only pass that loads the
   scene's pixels. The overlay is an interface with one `record()` call, so
   `plato::render` never includes ImGui. `ui::DebugUi` implements it and owns the ImGui
   context. SDL events reach ImGui through the platform layer's raw event hook. Input is
   shared, not split: the game reads a copy of the input state with the devices ImGui
   wants hidden (`InputState::hide_mouse` / `hide_keyboard`, which yield clean action
   releases). While the mouse flies the camera, ImGui ignores the mouse instead.

3. **Backend constraints, stated where they apply.**
   - The Vulkan backend cycles its vertex buffers through `ImageCount` sets, so
     `ImageCount` is at least the frames in flight. Tested with 1, 2 and 4 under
     validation.
   - It uploads textures (the font atlas) with its own submit and a queue wait-idle.
     That happens at start-up and when fonts change, never per frame.
   - Its pipeline is built for the swapchain's colour format. If that format ever
     changes, the pipeline is rebuilt after a device wait. That is rare enough that a
     stall is fine.
   - ImGui's styles assume a non-sRGB target. Drawn into the sRGB swapchain they would
     come out washed out, so the style's colours are converted to linear at start-up.
   - No `imgui.ini` is written.

4. **GPU timings from timestamp queries, per frame slot.** `rhi::GpuProfiler` writes a
   timestamp at the start and end of each frame and around each zone, into a block of
   queries owned by the frame slot. Results are read right after the renderer's
   timeline wait for that slot. The GPU has finished by then, so reading never stalls;
   the price is that the numbers are `frames_in_flight` frames old. Timestamps use
   `ALL_COMMANDS`, so a zone runs from the end of the previous work to the end of its
   own. Overlapping passes credit only the time a pass adds. This is why `Meshes` reads
   0.002 ms: its draws overlap the sky's shading. A GPU whose queue cannot keep
   timestamps gets a profiler that times nothing. Tracy's own GPU zones were not used:
   they need calibrated timestamps and their own context, and the panel already shows
   these timings.

5. **One scope for labels and timing.** `rhi::GpuScope` opens a
   `VK_EXT_debug_utils` label (RenderDoc, Nsight and validation messages show it) and a
   profiler zone together, so every pass is named in the same place in both tools. The
   passes are `Uploads`, `Sky`, `Meshes` and `Overlay`. Labels are on whenever the
   instance has debug utils, which every desktop driver has, validation or not.
   Validation messages quote the label of the command at fault: the first bug this
   caught, a missing barrier in a test, was reported "by another
   vkCmdFillBuffer[First fill]".

6. **GPU memory from VMA's budget.** `Device::memory_heaps()` reports each heap's size,
   this process's usage and budget (`VK_EXT_memory_budget`, refreshed once per frame
   through `vmaSetCurrentFrameIndex`), and what Plato's allocator holds.

7. **Tracy, compiled in only for profiling builds.** `core/profile.hpp` wraps Tracy in
   `PLATO_PROFILE_ZONE`, `PLATO_PROFILE_FRAME`, `PLATO_PROFILE_PLOT` and
   `PLATO_PROFILE_THREAD_NAME`. Outside profiling builds the macros compile to nothing.
   `PLATO_ENABLE_TRACY` is off by default and on in the `relwithdebinfo` preset.
   - The client is v0.15.0, matching the profiler GUI.
   - It records only while a profiler is connected (`TRACY_ON_DEMAND`).
   - It listens on localhost only and never broadcasts its presence on the network.
   - Its crash handler is off: Plato's asserts report failures themselves.
   - Zones mark the main loop's stages, the renderer's steps (waiting for the GPU,
     hot reload, rebuilds, acquire, record, present), ImGui, and shader compiles on
     their worker thread. The frame mark is set at the end of each loop iteration.

## Results

- **Overhead (RTX 2080 Ti, 1280×720, Debug):** GPU frame 0.54 ms. The sky is 0.42 ms
  (its five-octave 3D noise), meshes add 0.002 ms, and the overlay 0.07 ms.
- **Milestone 1:** the resize stress test (1200 frames, 225 swapchain rebuilds,
  37 minimize/restore cycles, 17 vsync toggles) with the stats panel drawn every frame:
  0 validation errors and 0 warnings, synchronization checks on.
- **Tests:** frame history and percentiles, byte formatting, and every stats section
  built into ImGui draw lists without a window or GPU. On a real device: GPU zones
  timing two buffer fills, plus memory heap statistics before and after a 48 MiB
  allocation. Input hiding yields clean action releases.
