# 0003: Frame architecture

- **Status:** accepted
- **Date:** 2026-12-15

## Context

Phase 1.1 kept one frame in flight: the CPU waited for the GPU every frame, and a
swapchain rebuild idled the whole device. Phase 1.2 lets the CPU and GPU overlap and
makes rebuilds (resize, minimize, vsync change) cheap and validation-clean.

## Decisions

1. **N frames in flight, default 2, configurable 1-4.** Each frame slot owns a command
   pool (reset whole each frame, `TRANSIENT`), one primary command buffer, and its
   "image acquired" semaphore. A slot is reused only after the GPU finishes the frame
   that last used it. Two slots let the CPU record frame n+1 while the GPU draws frame
   n. More adds latency for little gain at these workloads.

2. **One timeline semaphore instead of per-frame fences.** Every submission signals the
   next value. Waiting for a slot means waiting for its value, and `completed()` is one
   number that answers both "is frame n done?" and "is this object safe to delete?".
   Uploads and compute work (later phases) will use the same counter.

3. **"Render finished" semaphores are per swapchain image, not per frame.** Presentation
   may still be waiting on a semaphore after the frame that signalled it has finished
   on the GPU. The semaphore for image i is safe to reuse only once image i is acquired
   again. Per-frame present semaphores are a known validation error.

4. **Deferred deletion.** `rhi::DeletionQueue` destroys objects once the timeline passes
   a given value. Destruction functions are `std::move_only_function`, so they can own
   what they free. The queue asserts it was flushed before it is destroyed.

5. **Swapchain rebuilds never stall.** The new swapchain is created with the old one as
   `oldSwapchain`. The old swapchain, its image views and the old per-image semaphores
   go to the deletion queue, due at `last_submitted + frames_in_flight`. The extra
   frames cover presentation, which the timeline does not track. (`VK_EXT_swapchain_maintenance1`
   present fences would make this exact. That is a later refinement if it ever matters.)
   A minimized window, or one with zero pixels, draws nothing and rebuilds nothing.

6. **An automated stress test.** `sandbox --resize-stress` resizes, minimizes, restores
   and toggles vsync every few frames. It runs under validation, including
   synchronization validation, and exits with a failure if any error is reported.

## Results

On the RTX 2080 Ti, 1,200 frames of `--resize-stress` (225 swapchain rebuilds, 37
minimize/restore cycles, 17 vsync toggles) gave 0 validation errors and 0 warnings. 1, 3
and 4 frames in flight were also clean.
