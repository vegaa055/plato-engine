# 0002: Vulkan setup

- **Status:** accepted
- **Date:** 2026-12-15

## Context

Phase 1.1 brings up Vulkan. The development machine builds with MinGW GCC, and the
Vulkan SDK ships an MSVC-format import library (`vulkan-1.lib`). The machine has two
GPUs: an RTX 2080 Ti (Vulkan 1.4) and an Intel UHD 630 (Vulkan 1.2 only). CI runners
have no GPU and usually no Vulkan loader.

## Decisions

1. **Vulkan 1.3 is the minimum.** Dynamic rendering (no `VkRenderPass` objects) and
   synchronization2 (clearer barriers) are core there, plus the 1.2 features Plato
   relies on: buffer device address, descriptor indexing, timeline semaphores, scalar
   block layout. Every desktop GPU of the last several years qualifies.

2. **No link-time dependency on Vulkan.** volk loads the loader (`vulkan-1.dll` /
   `libvulkan.so.1`) at run time, and the headers are fetched (Vulkan-Headers, pinned to
   the SDK version in use). Consequences:
   - building needs no Vulkan SDK, on any compiler, including CI;
   - a machine without Vulkan gets a clear error instead of a missing-DLL crash;
   - device-level calls go straight to the driver (`volkLoadDevice`).

   The SDK is still needed to *run* with validation layers, and (from Phase 1.3) for the
   shader compiler.

3. **vk-bootstrap for instance, device and swapchain setup; Plato ranks the GPUs.**
   vk-bootstrap filters GPUs by Plato's requirements, but `choose_gpu` picks among the
   suitable ones: discrete, then integrated, then virtual, other and CPU; then most
   device-local memory; then driver order. `--gpu N|NAME|integrated` overrides. The rule
   is a pure function with unit tests, and the log lists every GPU with the reason an
   unsuitable one was skipped.

4. **VulkanMemoryAllocator for GPU memory**, compiled once in `rhi/src/vma.cpp` and fed
   volk's function pointers.

5. **Validation is on in Debug builds, with synchronization validation.** Messages go to
   the Plato log and are counted. Smoke runs fail on any validation error. Loader messages
   about driver quirks (an ICD that does not export some function) are logged at debug
   level, since they are not about our usage. A missing validation layer is a warning,
   not an error.

6. **Every object gets a debug name** (`Device::set_debug_name`, typed on the handle) so
   validation messages and RenderDoc captures say which buffer or image is involved.

7. **Swapchains are sRGB** (`B8G8R8A8_SRGB`, falling back to `R8G8B8A8_SRGB`): colours
   are linear everywhere in the engine and encoded by the hardware. Vsync (FIFO) is the
   default; without vsync, MAILBOX, then IMMEDIATE.

## Notes

On the development machine (RTX 2080 Ti, driver 610.88), the first run of a newly built
executable can take 10-20 s to create its swapchain, with or without validation. Every
later run of the same executable takes about 0.2 s. It is a one-time, per-program cost
outside Plato (most likely the driver or OS setting up for a new application), so
nothing is designed around it, but it explains a slow first launch after a fresh build
directory.
