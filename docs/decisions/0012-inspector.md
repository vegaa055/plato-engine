# 0012: The inspector, generated from reflection

- **Status:** accepted
- **Date:** 2026-12-16

## Context

Phase 2.6 closes the engine spine: any component on any entity, and any loaded
definition, should be editable while the engine runs, with no UI code per type. Reflection
(ADR 0008) already knows every registered type's fields, their types and addresses, and
can read, write and validate values type-erased. World files (ADR 0010) and the asset
registry (ADR 0009) give the two places data lives at run time: components in the world,
definitions in the registry. Milestone 2 asks that a JSON scene be edited in this
inspector, saved, reloaded identically and hot-reloaded.

## Decisions

1. **Widgets are chosen by field type, not written per type** (`ui::edit_value`).
   - Every primitive the TypeRegistry starts with has a widget: checkbox, drag fields
     (speed about 1% of the value, so kilograms and kilometres both drag usefully), text
     field, vectors, quaternions. Registered structs nest as tree nodes.
   - Quaternions are edited as yaw, pitch and roll in degrees and normalized on the way
     back. People think in angles; the representation flips near pitch = ±90°, which is
     acceptable for a debugging tool.
   - A `vec3`/`vec4` whose field name says "color", "colour" or "tint" gets a colour
     picker. A naming convention, not an annotation: reflection has no attributes yet.
   - A field reflect does not know (an `AssetRef`, an enum, a container) shows "no
     editor". The whole value can always be edited as JSON instead, so nothing is out of
     reach. Widgets for those types come when reflection learns them.

2. **Components are edited in place; edits that break validation are undone.**
   - `ComponentType` gains `get` (a mutable pointer) and `storage_id`. Before each frame's
     widgets the inspector keeps the component's JSON. After an edit it runs the type's
     `validate()`; on failure it reads the JSON back and shows the error. A value the
     simulation sees is therefore always one its type accepts.
   - The inspector is drawn between frames' systems (in the app's UI pass), so editing
     in place never races a system, parallel or not (ADR 0011).
   - After any edit to an entity with a transform, it is settled (world and previous
     transforms updated), so a moved entity appears where it is put instead of streaking.
   - Only saved components (`ComponentTypes`) are editable. Run-time components are listed
     read-only: they are derived, and editing them would be overwritten or worse.
   - The entity's name (`plato.Name`, the file's `"name"`) is edited at the top.

3. **Definitions are edited as a copy, published like a reload.**
   - `AssetRegistry` gains `loaded()`, `copy(id)`, `replace(id, data)` and
     `save(id, data)`. The copy is made through JSON (the type-erased copy that already
     exists), never shared, so nothing else sees half an edit.
   - `replace` validates, then publishes the copy at the next `update()` exactly as a
     hot reload does: the version goes up, every handle sees it, `AssetRef::take_update`
     fires. Systems that copy definitions into components (Ship tuning) need nothing new.
   - `save` writes pretty JSON with `"$type"` at the current version and `"$id"` to the
     asset's file. With hot reload on, the registry then reloads what it wrote, so the
     file stays the single source of truth.
   - When the asset changes underneath unedited values (a hot reload), the inspector
     follows it; when there are edits, it warns instead of discarding them.
   - `TypeInfo::write_json` takes a header, so a type-erased value can be written as a
     complete document.

4. **Saving the scene is the app's call.** The sandbox's "save over the scene file" writes
   the running world to the scene asset's file with its own `"$id"`; hot reload then
   rebuilds the scene from it. The engine does not decide which world goes to which file:
   a save of a running simulation also captures its state (velocities, positions), which
   is right for the sandbox and wrong for, say, a level editor working on a paused copy.

## Consequences

- A new component or definition type is inspectable the moment it is registered.
- Undo, multi-entity editing, picking in the viewport and gizmos (ImGuizmo) are left for
  the tools phase; so are widgets for enums, containers and asset references, which need
  reflection to describe those types first.
- The inspector's logic (undoing an invalid edit, adding default components, labels) is
  plain functions with tests; the widgets themselves are covered by a smoke test that
  draws every tab with ImGui and no window or GPU, checking that drawing changes nothing.
