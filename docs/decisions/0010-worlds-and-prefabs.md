# 0010: Worlds, prefabs and the command buffer

- **Status:** accepted
- **Date:** 2026-12-16

## Context

Phase 2.4 makes a whole world data. A world file creates entities, a prefab ("archetype"
in the roadmap: a definition entities are spawned from) creates one entity and its
children many times, and a save writes the running world back out. Spawning while systems
iterate also needs a safe place for structural changes. This is the last piece the Phase 2
milestone needs before the inspector: a scene defined in JSON that loads, saves, reloads
identically and hot-reloads.

## Decisions

1. **A command buffer, applied after every system.**
   - *Amended 2026-12-16 (ADR 0011):* each system now has its own queue,
     `context.commands()`, applied in system order when its stage ends. A system with no
     declared access is a stage of its own, so for it the behaviour below is unchanged.
     `world.commands()` remains for code outside systems.
   - `world.commands()` (a `Commands`, kept in the world's resources) queues destroy,
     emplace, remove, set_parent, and any `void(World&)` with `push`.
   - The schedule applies the queue after each system, not at the end of the phase. So the
     next system sees the changes, and a phase reads like straight-line code.
   - Commands run in order. Commands queued by a command run in the same `apply`.
   - A command for an entity destroyed meanwhile does nothing.
   - Creating an entity stays immediate (`world.create()`): it is safe during iteration,
     and a new entity has no components a view could see yet.

2. **World files nest the hierarchy and contain no entity ids.**
   - `plato.World@1` holds `entities`. Each entity has an optional `name`, an optional
     `prefab`, `components` by type name, and nested `children`.
   - The hierarchy is the nesting, so loading needs no id remapping.
   - Known limit: a component cannot yet refer to another entity (a `FrameParent`, say).
     When one needs to, saves will give such entities file-local ids and loads will remap
     them. That comes with the first component that needs it, not before.
   - `plato.Name` is the entity's `name` in the file, not a component entry.

3. **Component values are header-less, with versions recorded once per file.**
   - Each component is the value as `reflect` writes it, with no `$type`.
   - The file's `types` map records each type's schema version. A type left out is at the
     current version. Older values are migrated as they are read.
   - `reflect::write_value` and `read_value` are new for this. They are as strict as file
     reads and run `validate()`.
   - `reflect::to_json` takes extra header strings, so a save can carry its own `$id`.

4. **Only listed components are saved.**
   - `ecs::ComponentTypes` lists the components a world file may hold, each a type
     registered with `reflect`.
   - Derived state stays out of files: `WorldTransform`, `Hierarchy`, and the sandbox's
     `Ship` and `ShipControls`. Systems rebuild it after a load.
   - World resources and the clock are not saved. A save is the entities. (Since ADR 0024
     it also holds the simulated time.)

5. **Prefabs are assets; instances override whole components.**
   - `plato.Prefab@1` holds one `root` entity. An entity naming a `prefab` gets the
     prefab's components, name and children first.
   - The entity's own components then replace the prefab's, whole: there is no field-level
     merge. Its own children come after the prefab's, and its own name wins.
   - Prefabs may use prefabs, at most 16 deep, so a prefab that uses itself fails instead
     of recursing forever.
   - `spawn_prefab` creates one at run time, optionally under a parent.
   - A save is a snapshot: instances are written out in full, with no link back to their
     prefab. Keeping the link (and writing only the overrides) waits for the editor, which
     needs it; until then, a snapshot that loads exactly is worth more.

6. **Spawning is all or nothing.**
   - If any component fails (unknown type, typo, refused by `validate()`, a future
     version), everything created so far is destroyed.
   - The error names the entity's path: `cube/moon: test.Health: ...`.
   - Spawned entities are settled: their world and previous world transforms match, so
     nothing streaks in from the origin on the first frame. (`ecs::settle`; `teleport`
     now settles the entity's descendants too.)

7. **Save, load and save again give the same file; a resumed run matches a straight one.**
   - Doubles are written in their shortest round-trip form.
   - Components are written by name and children in hierarchy order. Top-level entities
     come in entity order, which is creation order in a world loaded into an empty
     registry, or one just cleared.
   - Tested in `tests/ecs/test_world_file.cpp`. Through the sandbox, a world saved at tick
     300, loaded and run 300 ticks more, is byte-identical to a straight run of 600 ticks
     (`--save-world`, `--world`).

8. **Assets are referenced from data with `AssetRef<T>`.**
   - It is written as the asset's name (`"def": "sandbox.ship"`). Its handle is found at
     run time with `resolve` (async) or `resolve_now`.
   - `take_update()` is true once per new version. It replaces the per-system bookkeeping
     of ADR 0009, where each system compared `version()` with the version it had copied.

9. **The sandbox's scene is data** (`assets/sandbox/scene.world.json`, prefabs in
   `assets/sandbox/prefabs/`).
   - `load_scene` spawns the file into a scratch world first, so a scene that fails
     (including on hot reload) leaves the running one alone. It then clears the world and
     spawns for real.
   - Placement moved from the ship's definition to the world: `sandbox.ShipDef@2` drops
     `start_position`, and a migration removes it from version 1 files.
   - A boost leaves a puff (the prefab `sandbox.prefabs.puff`) that expires through the
     command buffer.
   - F5 and F9 quick-save and quick-load.
