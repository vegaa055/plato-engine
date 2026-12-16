# 0011: Events, the job system and parallel systems

- **Status:** accepted
- **Date:** 2026-12-16
- **Amends:** 0010 (when commands are applied), 0009 (who runs background loads)

## Context

Phase 2.5 gives the engine more than one thread to work on and a way for systems to talk
without sharing ad-hoc resources. Until now every system ran on the main thread, one after
another; the asset registry kept its own worker threads; and input reached the simulation
through a hand-made `ShipCommands` queue that one system drained. Physics (Jolt), voxel
meshing and N-body forces will all want worker threads soon, so the pool should exist
once, in `core`, and the schedule should be able to run independent systems at once
without giving up determinism (ADR 0007: same inputs, same results, every run).

## Decisions

1. **One job system, in `core`: `plato::JobSystem` over enkiTS.**
   - enkiTS v1.12 (zlib licence) is small, has priorities and lets a waiting thread run
     other tasks, so a job may wait on its own sub-work without deadlocking the pool.
     Taskflow's graph model is more than this needs, and its executor is heavier.
   - enkiTS is linked PRIVATE and hidden behind a pimpl. `core` still exposes nothing but
     the standard library and GLM; the dependency rule now reads "and enkiTS, privately".
   - API: `parallel_for(count, min_range, fn(begin, end, thread))` (blocking; the caller
     runs a share), `submit(job, priority) -> JobHandle`, `wait(handle)`, `wait_all()`.
   - Two priorities. High is frame work, waited on soon. Low is background work (asset
     loads). A thread waiting in `parallel_for` runs only high-priority jobs, so a long
     load never holds up a frame's parallel stage on the waiting thread.
   - enkiTS's rule stands: only the creating thread and jobs may use the system. Asserted.
   - Default size: one worker per hardware thread, less one (the main thread is the last).

2. **Asset loads are low-priority jobs.** The registry's own threads are gone.
   `AssetRegistryDesc::jobs` replaces `worker_threads` and is required. The registry
   keeps the handles of its loads; destroying it marks them stale (a load that has not
   started does nothing) and waits for them. The job system must outlive the registry.
   The shader library's compile stays on `std::async`: it waits on an external process
   and would block a worker for its whole run.

3. **Events: `Events<T>` queues, one resource per type, with per-reader cursors.**
   - `add_events<T>(world, cadence)`, `send_event(world, value)`,
     `read_events<T>(world, context)`.
   - Every reader sees every event once, in order. A reader's place in each queue is its
     own (an `EventCursor`, kept per system by the schedule), so readers never compete for
     events, and adding a reader changes nothing for the others.
   - Events are kept for two updates of their queue, then dropped. Sequence numbers make
     a stale cursor skip what was dropped instead of re-reading.
   - **Two cadences.** Frame queues update before the Input phase (for events read once a
     frame). Tick queues update after PostSim (for events read by the simulation): they
     wait through frames that run no tick, and while paused, so input is never lost
     between frames and ticks. The old "drained by the next tick" queue is a tick queue.
   - `clear_events(world)` empties all queues (a new scene). Cursors stay valid.

4. **Systems declare what they touch; non-conflicting neighbours run at once.**
   - `schedule.add(phase, name, fn, Access().read<A>().write<B>().read_resource<R>()
     .send_events<E>())`. Two systems conflict if one writes a type the other reads or
     writes.
   - A system with no declaration conflicts with everything and runs alone, so old code
     stays correct. `Access::none()` declares that a system touches nothing shared.
   - **Stages, not a graph.** Consecutive enabled systems are packed greedily: a system
     joins the current stage unless it conflicts with something already in it. Stages run
     in order; a stage's systems run through `parallel_for`. This keeps the add order as
     the one source of truth (a system never runs before one added earlier that it
     conflicts with) and is cheap to recompute when systems are enabled or disabled.
     A dependency graph could start a system earlier, across stage lines; that waits
     until a phase is busy enough to show the difference.
   - Before a parallel stage, the storage of every declared component is created, so
     views made at once on several threads never create storage.
   - Declarations are promises; nothing checks them at run time. Structural changes are
     checked: `World::create`, `destroy` and `world.commands()` assert outside a parallel
     stage.

5. **Each system has its own command queue, applied when its stage ends** (amends 0010).
   - `context.commands()` replaces `world.commands()` inside systems. The queues are
     applied in system order after the stage, then `world.commands()` (for code outside
     systems), so the result does not depend on which thread finished first.
   - Without a job system the schedule still applies commands per stage, not per system.
     So a schedule gives the same results with or without threads: a system sees changes
     queued in earlier stages, never those of its own stage. Systems with no declaration
     are a stage each, so for them nothing changed from 0010.
   - `SystemContext` also gains the system's event cursors and the `JobSystem*`, for a
     system that wants to split its own loop.

## Consequences

- The sandbox's Sim phase runs as five stages: [Store previous transforms, Ship tuning]
  [Ship commands] [Exhaust, Ship thrust] [Integrate velocity] [Spin, Expire]. Ship
  commands sends `Boosted` events; a new Exhaust system turns them into puffs. The stats
  panel shows each system's stage.
- `--no-parallel` runs every system on the main thread, `--threads N` sizes the pool. A
  headless run saves byte-identical worlds in parallel, sequentially and with one
  worker; a test checks the same for the ECS fixtures.
- Extract and Render systems declare nothing and run alone: the renderer is not
  thread-safe. Recording command buffers on several threads is a renderer project of its
  own.
- The asset registry and its handles still belong to the main thread. Systems running in
  parallel may read handles (`AssetRef::take_update`, `*ref`), never load.
- Wrong declarations are races, not errors. A debug-only access checker (wrapping views)
  is possible later if they turn out to be easy to get wrong.
