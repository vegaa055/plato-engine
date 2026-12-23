# 0040: A render graph: passes say what they use, and the barriers follow

- **Status:** accepted
- **Date:** 2026-12-23

## Context

Until now each pass recorded its own barriers, and each one named the pass before it: which
stage to wait for, which layout the image was in. That was fine for a shadow map and one scene.
Phase 7 adds an HDR target, bloom at several sizes, culling on the GPU and a depth pyramid. Each
of those would change the barriers of its neighbours, and a wrong one often shows no fault on the
computer it was written on.

## Decisions

1. **A frame is a list of passes, built anew each frame.** A pass says what it does with each
   image or buffer (`Use`: colour attachment, sampled by fragments, copied from, ...) and gives
   a function that records it. The code is in `engine/render/src/render_graph.hpp`, internal to
   the renderer.
2. **The plan is made without Vulkan calls.** `graph_plan.hpp` takes the declarations and returns
   which passes run, the barriers before each, and which images share memory. So it is tested on
   any computer, CI included, and `RenderGraph` only carries it out.
3. **Passes run in the order they were added.** The graph does not reorder them: the order is
   easy to read in the code, and one queue gains little from another.
4. **One barrier serves all the reads up to the next write.** All that a pass must wait for goes
   into one command before it.
5. **A pass nobody needs is dropped:** one that only makes images of the graph's own that no
   later pass uses.
6. **Images made for the frame only belong to the graph.** It works out their usage from the
   passes, does not store what nobody reads, and lets images that are never needed at once take
   turns in the same memory. They are kept from frame to frame and made again when the size, or
   which passes run together, no longer fits. The depth buffer is the first.
7. **What outlives the frame is imported,** with the state its owner keeps for it (the shadow
   map, the sky's cube map, the swapchain's image). The graph reads the state and brings it up to
   date.
8. **A frame that makes no sense is an error naming the pass and the image:** reading what
   nobody wrote, or writing something that the same pass reads.

## Tested

- The barriers of the renderer's own frame, written out by hand.
- 3,000 random frames, each run three times over: a small model of Vulkan's rules, written apart
  from the planner, checks that every use sees the last write, waits for what it replaces, and
  finds its image in the right layout.
- Ten deliberate faults put into the planner, one at a time: the tests caught them all.
- On a GPU, under the validation layers: four images sharing one block of memory keep their
  pictures, across frames in flight.
- 26 pictures from 13 views (shadows, terrain, voxels, particles, orbit lines, stars, the tour to
  the galaxies) are the same in every pixel as before the graph.
- Synchronisation validation reports nothing with 1, 2 and 4 frames in flight, while the window
  is resized over and over, and while pictures are taken.

## Measured

Release, RTX 2080 Ti, 1280 × 720, the sandbox's own scene, four runs each. The GPU takes about
1.1 ms a frame before and after, and the CPU about 1.5 ms: any difference is smaller than that
between two runs of the same program.

## Consequences

- **A new pass declares its uses and records no barriers** for them.
- **Everything is tracked whole.** A pass cannot read one mip or layer of an image while it writes
  another. Bloom's chain of sizes is a chain of images, and a depth pyramid needs its own barriers
  inside its pass, or tracking by mip.
- **What a pass does not declare is not waited for.** Synchronisation validation (on with
  `--validation`) finds most of that.
- **Two things stay outside:** uploads, whose own barrier makes everything after them wait, and
  the particle solver, which submits its own work.
- **There are no buffers of the graph's own yet.** Culling on the GPU (ADR 0042) keeps its own from
  frame to frame and imports them.
- **Sharing saves nothing yet:** the depth buffer is the only such image. It starts to count with
  HDR and bloom (Phase 7.2).
