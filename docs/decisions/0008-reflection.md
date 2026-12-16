# 0008: Reflection, definition files and schema versions

- **Status:** accepted
- **Date:** 2026-12-16

## Context

Phase 2.2 gives data a life outside the program. The architecture says every definition type
is registered once with `reflect`. That one registration provides JSON files, a binary format,
the inspector (2.6) and diffing. Every file names its type and schema version as `$type`, and
an old version is migrated, never misread.

## Decisions

1. **glaze v9.1.0 does the reading and writing.** It reflects plain aggregates at compile
   time: member names, count and references, with no macros or per-type lists.
   - GLM vectors and quaternions get a `glz::meta` as arrays: `[x, y, z]`, and quaternions
     `[w, x, y, z]` in the order of glm's constructor. This lives in `reflect/glm.hpp`.
   - A registered type must be an aggregate declared at namespace scope. glaze cannot
     reflect types declared inside a function.

2. **The registry is a value, not a global.** `reflect::TypeRegistry` belongs to whoever
   owns the program: the sandbox builds one in `main`. Tests build their own, and two
   registries never interfere.
   - It starts with the primitives: `bool`, the integers, `f32`, `f64`, `string`, and
     GLM's float and double vectors and quaternions.
   - `add<T>(name, version)` records the name, version, size, alignment and fields.
     Each field has a name, a type key and an accessor that returns its address in an
     object. Each type also gets type-erased JSON and binary read/write functions.
   - Type keys are per-program addresses (`type_key<T>()`). Files use names, never keys.
   - Lookup by name is `find(name)`; lookup by key is `find_key(key)`. They are not
     overloads, because a string literal converts to a `const void*` key before it
     converts to a `string_view`.

3. **Files are strict, so typos are errors.**
   - An unknown key is an error. So is an array too short for its target (`[1, 2]` for a
     `dvec3`): glaze's `error_on_missing_array_elements` is on.
   - The error message gives the line and column in the file as written. For a file at
     the current version, the reader blanks the `"$type"` member out with spaces and
     reads the original text, so positions don't move.
   - A missing key keeps the member's default. Adding a member with a default therefore
     needs no new version.
   - Renaming a member, removing one, or changing its meaning or unit needs a new
     version and a migration.
   - Doubles round-trip bit for bit, and the tests check it.

4. **Migrations work on generic JSON, one version at a time.**
   - A `MigrationFn` takes the document's members (`glz::generic`, in their original
     order) and upgrades them from version *n* to *n + 1*. The helpers are
     `find_field`, `rename_field`, `remove_field` and `set_field`.
   - Reading a version-1 file at version 3 runs 1→2 and then 2→3.
   - A missing step makes files from before the gap unreadable rather than
     half-converted.
   - A file newer than the build is refused.
   - Migrations run on the file's data, never on C++ objects. The old C++ type need not
     exist any more.

5. **Binary is BEVE behind a small header.**
   - Layout: `PLTB`, a container version (u16), the type name (u16 length, then bytes)
     and the schema version (u32), all little-endian, followed by glaze's BEVE.
   - BEVE keeps member names, so reordering members never breaks a file. It is still
     smaller than the JSON (the tests check it), and it skips the text parsing.
   - A file at the current version is read directly. An older one is converted to JSON
     and runs the same migrations, so there is one migration path, not two.
   - The format is the cooked form for Phase 2.3 and is not yet used by an app.

6. **Who registers what.**
   - `ecs::register_types` registers `plato.Transform`, version 1. `plato_ecs` links
     `plato_reflect` privately, so glaze stays out of every ECS user's includes.
   - `Hierarchy` is not registered. Its entity links mean nothing outside one world
     and need remapping on load, which is Phase 2.4's world files.
   - The sandbox registers `sandbox.ShipDef`, `sandbox.Ship`, `sandbox.Velocity` and
     `sandbox.Spin`.

7. **The sandbox's ship is data.**
   - `assets/sandbox/ship.def.json` holds the mass, thrust, boost and start position
     that were constants in `scene.hpp`. `load_ship_def` reads it and checks the values
     (positive mass, no negative thrust).
   - A CMake target (`plato_assets`) copies `assets/` to `<build>/bin/assets`. Apps find
     it there through `executable_directory()`, as they find shaders.
   - The headless check takes its acceleration from the same file.

## Results

- **Determinism:** the headless check is unchanged to every printed digit (+0.166667 m
  Euler error, 20.000000 m/s). With `"mass": 500` it gives 40 m/s, as it should.
- **Errors, as the sandbox prints them:**
  - a typo in `ship.def.json` gives `4:4: unknown_key`, with the line;
  - `@2` gives "the file is at version 2, newer than this build reads (1)";
  - a negative mass and a two-element position are each refused.
- **Tests** (`plato_reflect_tests`):
  - registration, its refusals, and field access by address;
  - exact JSON layout and bit-exact doubles;
  - strictness and error positions; `$type` anywhere in the object, with escaped
    strings around it;
  - migration chains, a failing migration, gaps and newer versions;
  - binary round trips, damaged and truncated binary files, and old binary files
    migrated through JSON;
  - the type-erased functions and the document helpers.

## Later

- **2.3:** the asset system loads definitions through the registry by `AssetId`,
  reloads `*.def.json` when it changes, and cooks to the binary form.
- **2.4:** world files: entities, their components (through the registry) and
  `Hierarchy` with its entity references remapped.
- **2.6:** the inspector walks `TypeInfo::fields`. Field metadata such as units, ranges
  and tooltips comes then, when there is a user for it.
- Enums, `std::optional` and containers as registered field types arrive when a
  definition needs them. glaze already reads and writes them; only the registry's
  type entry is missing.
