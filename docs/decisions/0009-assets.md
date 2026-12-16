# 0009: The asset registry, handles and hot reload

- **Status:** accepted
- **Date:** 2026-12-16

## Context

Phase 2.3 makes definitions assets. Code asks for one by `AssetId` and gets a counted
handle. The registry loads it in the background and reloads it when its file changes. The
roadmap's milestone for Phase 2 ends with a scene that "hot-reloads when its file changes
on disk"; this is the part of that for definitions.

## Decisions

1. **The asset ID lives in the file, as `"$id"`.**
   - A file names its type and itself:
     `{"$type": "sandbox.ShipDef@1", "$id": "sandbox.ship", ...}`.
   - Code asks by ID, never by path, so files can move or be renamed freely.
   - `AssetId` is core's existing 64-bit FNV-1a hash of the name (`"sandbox.ship"_id`).
   - The architecture's example used a plain `"id"`. It is `"$id"` instead, because of the
     next decision.

2. **`$` keys are the file's header, not the type's** (a change to `reflect`).
   - Reading a type skips every top-level `$` member and checks `"$type"`. Migrations never
     see them.
   - So a definition struct holds only its data: no `id` member, and no name it could
     disagree with its file about.
   - `peek_json_header` reads the header without reading the type.
   - Error positions still refer to the file as written: the header members are blanked,
     not removed, as in ADR 0008.

3. **Definitions check themselves** (a change to `reflect`).
   - A type with a member `Result<> validate() const` has it run after every read: JSON,
     binary, migrated or not. `TypeInfo::validate` exposes it for the inspector (2.6).
   - The sandbox's range checks moved into `ShipDef::validate()`, so a hot reload with a
     negative mass is refused like a typo is.

4. **The index is built at start-up from headers.**
   - `AssetRegistry::create` reads the header of every `*.json` file under the root, in
     path order, so the result is the same every run.
   - Problems are logged and kept in `issues()`: a file that isn't JSON, has no `$id` or
     an invalid one, a name used twice, or two names with the same hash. The other assets
     stay usable.
   - With hot reload, new files join the index. A file whose `$id` changes moves to the
     new name.

5. **Handles count references; the registry holds none.**
   - `AssetHandle<T>` shares a slot (`std::shared_ptr`). The registry keeps a `weak_ptr`,
     so an asset unloads when its last handle goes and loads again when next asked for.
   - A hot reload replaces the slot's data in place. Every handle sees the new version,
     and `version()` goes up.
   - Code that copies values out of a definition compares `version()` with the version
     it copied. The sandbox's "Ship tuning" system does this.
   - `pin()` keeps one version alive across reloads.
   - A failed reload keeps the last good data. `error()` says why until a later reload
     succeeds, so a half-typed edit never takes down a running simulation.

6. **Loading runs on the registry's own worker threads until Phase 2.5.**
   - The roadmap said "async load via the job system", but the job system comes in 2.5.
   - Meanwhile the registry has a small pool (`std::jthread`, default 1 thread). A worker
     gets a copy of everything a load needs, never the slot itself.
   - *Amended 2026-12-16 (ADR 0011):* the pool is gone. Loads are low-priority jobs on the
     app's `JobSystem` (`AssetRegistryDesc::jobs`), and destroying the registry waits for
     them. The rest of this decision stands.
   - Results wait in a queue until `update()` publishes them on the owning thread. Handles
     therefore change only between frames, and readers need no locks.
   - A newer request supersedes an older one: each load carries a serial number, and a
     result whose slot has gone is dropped.
   - `load_now` loads on the calling thread, for start-up and tools. `wait_idle` lets tests
     and loading screens wait for the queue.
   - Phase 2.5 swaps the pool for the job system behind the same interface.

7. **Hot reload uses core's polling `FileWatcher`**, as shader hot reload does.
   - `update()` checks the files every 0.25 s.
   - A change is acted on once the file has settled, so a reload never reads a
     half-written save.
   - Only assets that someone holds are reloaded. The others load fresh when next asked
     for.

8. **In development, apps read the source folder.**
   - The build writes `<bin>/assets.source`, naming the source tree's `assets/` folder.
   - With hot reload on, `find_asset_root` uses that folder, so saving a file in the editor
     is enough: no rebuild, no copy.
   - Without hot reload (headless runs, shipped builds), apps read `<bin>/assets`, the
     copy the `plato_copy_assets` target makes.

## Results

- **Sandbox, live:** with the sandbox running, editing `assets/sandbox/ship.def.json`
  gave:
  - `max_thrust` set to 8000: "Reloaded sandbox.ship (version 2)", and the ship flew at
    8 m/s² within a second of the save;
  - a typo: refused with `5:4: unknown_key` and the line, while the ship kept version 2;
  - a negative mass: refused by `validate()`, also keeping version 2;
  - restoring the file: version 3, back to 2 m/s².
  - Vulkan validation reported 0 errors throughout.
- **Determinism:** the headless check is unchanged (+0.166667 m, 20.000000 m/s).
- **Tests:**
  - `plato_assets_tests`: names; the index and each kind of issue; shared handles and
    their counts; unloading and loading again; background loads published only by
    `update()`; errors at once and in handles; retries; migrations on load.
  - Hot reload: edits, broken edits keeping data, recovery, unheld assets, new files,
    `$id` changes, and no watching when it is off.
  - 64 loads on 4 threads, and loads dropped mid-flight.
  - `find_asset_root`.
  - The suite passed 30 runs in a row.
  - `plato_reflect_tests` gained header-key and `validate()` cases.

## Later

- **2.4:** worlds and prefabs load through the registry. `AssetRef<T>` (a typed reference
  inside a definition, read from a name) arrives with the first definition that refers
  to another. The registry will then load dependencies and reload dependents.
- **2.5:** the job system replaces the worker pool.
- **2.6:** the inspector edits definitions and saves them, keeping `$id`.
- **Cooking:** binary files (ADR 0008) keyed by `AssetId`, and checking hash collisions
  across a whole project, belong with packaging and are not needed yet.
- Deleted files are not noticed: the watcher reports changes and new files only. A held
  asset whose file is deleted keeps its data and stays in the index.
