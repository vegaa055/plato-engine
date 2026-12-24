# Plato Engine — Architecture

> *The simulation is the Form; the rendered image is the shadow on the cave wall.*

Plato Engine is a C++ engine for space and science-fiction environments with
simulation at its core: Newtonian and N-body physics first, everything else built
around them. This document sets out the rules the code follows. [ROADMAP.md](ROADMAP.md)
sets out the order it gets built in.

---

## 1. Design pillars

1. **The simulation is the source of truth. Rendering only observes it.**
   The `sim` and `physics` modules never include renderer, window or GPU headers.
   The simulation runs headless: as a CLI batch runner, in tests, or on a server.
   The renderer reads *snapshots* of simulation state and interpolates between them.

2. **Keep data and behavior apart.**
   - *Definitions* are immutable, shared data assets on disk (a planet's mass, a ship's thrusters).
   - *Components* are plain structs holding per-entity mutable state (position, velocity, fuel).
   - *Systems* are functions that turn components (and definitions) into new components.
   - Systems never call each other directly. They talk through components, events and queues.

3. **Precision by layer.** Simulation uses `double` (SI units, metres, seconds, kilograms).
   The GPU uses `float`. The conversion happens at a single boundary: camera-relative
   positions computed in double, then cast to float.

4. **Determinism.** Fixed simulation timestep, explicit system order, seeded RNG, no
   wall-clock reads inside the simulation. The same scenario plus the same inputs always gives
   bit-identical snapshots on the same build. That property unlocks replays, regression tests and
   (later) lockstep networking.

5. **Handles, not pointers.** Cross-system references are generational handles (`Handle<T>`)
   or asset IDs, never raw pointers. This keeps things safe across reloads, serialization and threads.

6. **Physics is checked against known answers.** Every integrator and solver has tests against
   analytic or published solutions: Kepler orbits, energy drift bounds, the figure-8 three-body
   orbit.

---

## 2. Module layout and dependency rules

```
plato-engine/
├─ engine/
│  ├─ core/       math aliases, logging, asserts, memory, containers, jobs, time, GUIDs
│  ├─ platform/   SDL3: window, input, file system, timers
│  ├─ reflect/    type registry, serialization (JSON text + binary cooked)
│  ├─ assets/     asset registry, handles, loaders, cooking, hot reload
│  ├─ ecs/        EnTT wrapper, scheduling, scene/world serialization
│  ├─ geometry/   CPU meshes: primitives, asteroids, shapes as definitions, optimising,
│  │              levels of detail, joints and clips, cooked .pmesh files, octrees of voxels
│  ├─ texture/    textures as definitions, cooked .ktx2 files (ADR 0044)
│  ├─ cook/       asset import (glTF) and the cooker: source files into cooked files
│  ├─ sim/        reference frames, integrators, N-body gravity (direct and Barnes–Hut),
│  │              diagnostics, orbits, time warp limits, star clusters, scenarios and
│  │              their runs
│  ├─ astro/      the real sky: UTC and TDB, JPL's ephemeris (CSPICE), worlds that start on
│  │              a date (ADR 0037)
│  ├─ physics/    Jolt bridge: rigid bodies and colliders, one space per frame,
│  │              gravity in falling bubbles (tides, turning frames), craft:
│  │              thrusters, fuel, reaction wheels, flight assist; voxel bodies
│  │              (chunks as boxes, rebuilt on edit), solid ground (ADR 0039), impact
│  │              events
│  ├─ voxel/      chunk storage, meshing, octrees (ADR 0045), generation, chunks as boxes
│  │              for colliders
│  ├─ terrain/    planets' ground: heights from definitions, patches of a cube-sphere
│  │              made on worker threads, choosing which to draw (ADR 0035)
│  ├─ rhi/        thin Vulkan layer: device, memory (VMA), pipelines, sync, descriptors
│  ├─ render/     render graph (ADR 0040), passes, materials, culling on the GPU (ADR 0042),
│  │              HDR and film (ADR 0041), air, rings, nebulae and plumes (ADR 0043),
│  │              traced shadows and reflections, voxels as octrees (ADR 0045),
│  │              camera, debug draw
│  │  └─ shaders/ Slang sources (lib/ for shared modules), compiled at build time
│  ├─ particles/  particle clouds moved by Vulkan compute (ADR 0034)
│  └─ ui/         Dear ImGui integration, inspectors
├─ apps/
│  ├─ cook/       plato-cook: cooks every asset that needs it (run by the build)
│  ├─ sandbox/    the interactive test-bed
│  ├─ simrun/     headless CLI: runs a ScenarioDef, writes CSV
│  └─ editor/     (later) the full editor
├─ assets/        source assets (JSON defs, glTF, textures)
├─ tools/         scripts that make source assets (a station's model, a moon's heights) and test
│                 scenes, and check the pictures of those
├─ tests/
└─ docs/
```

**Dependency direction (arrows point at what is depended on):**

```
ui ──► render ──► rhi ──► platform ──► core
 │       │
 │       ├──► geometry ──► reflect, core   (MeshData is geometry's)
 │       ├──► texture ──► reflect, core   (TextureData is texture's)
 │       ├──► reflect   (MaterialDef is a reflected definition)
 │       └──(reads snapshots only)──► sim
 └──► ecs (world and schedule panels)
physics ──► sim ──► ecs ──► assets ──► reflect ──► core
physics ──► voxel   (voxel bodies' colliders; ADR 0029)
physics ──► terrain   (planets' solid ground; ADR 0039)
voxel  ──► geometry, reflect, core   (apps own volumes and upload the meshes; ADR 0016)
terrain ──► geometry, reflect, core   (apps upload the patches and draw them with render; ADR 0035)
cook   ──► geometry, texture, assets, reflect, core   (tools and development builds; ADR 0018)
texture ──► reflect, core   (render uploads what it reads; ADR 0044)
sim    ──► ecs, reflect, core   (frames are entities; ADR 0019. Integrators: ADR 0020. N-body: ADR 0021. Probes: ADR 0022. Orbits: ADR 0023. Time warp: ADR 0024. Scenarios: ADR 0025)
particles ──► render (a particle's layout), rhi, sim, core   (ADR 0034)
physics ──► sim, voxel, terrain, ecs, assets, reflect, core; Jolt privately   (ADR 0026. Gravity: ADR
                                                              0027. Craft: ADR 0028. Collision:
                                                              ADR 0029. On rails and off:
                                                              ADR 0030. Joints and docking:
                                                              ADR 0031. Across frames:
                                                              ADR 0032. Ground: ADR 0039)
```

- `sim` **never** depends on `render`, `rhi`, `platform` or `ui`.
- `core` depends on nothing but the standard library and GLM, and privately on enkiTS
  (hidden behind `plato::JobSystem`; ADR 0011).
- `ecs` depends on `core`, EnTT, `reflect` (to register and save components) and `assets`
  (world files and prefabs are assets; ADR 0010).
- `assets` depends on `reflect` and `core`. Apps hold the registry and give systems handles
  (ADR 0009).
- `cook` (fastgltf, privately) is for tools and development builds. What reads cooked
  files at run time, the `.pmesh` codec, is `geometry`'s, so a shipped program needs no
  importer (ADR 0018).
- If a module needs something from a module "above" it, add an event or interface in the lower
  module. Do not add an include upward.

---

## 3. The frame: simulation and rendering

```
 ┌──────────── Simulation (fixed dt, double precision) ─────────────┐
 │ input → commands → [ forces → integrate → Jolt step → events ]   │
 │                        → publish SimSnapshot[n]                  │
 └──────────────────────────────┬───────────────────────────────────┘
                                │  triple buffer (lock-free handoff)
 ┌──────────────────────────────▼───────────────────────────────────┐
 │ Render (variable rate, float, camera-relative)                   │
 │ interpolate(snap[n-1], snap[n], α) → extract                     │
 │                    → render graph → present                      │
 └──────────────────────────────────────────────────────────────────┘
```

Systems run in five phases (ADR 0007), mapped onto this loop:

| Phase | Runs | Does |
|---|---|---|
| `Input` | once per frame | input becomes intent: control components, events |
| `Sim` | once per tick | the deterministic simulation; first saves the previous world transforms |
| `PostSim` | once per tick | derived state: world transforms from the hierarchy |
| `Extract` | once per frame | the last two ticks, interpolated by α, become render data |
| `Render` | once per frame | render data goes to the GPU |

Within a phase, systems run as if in the order they were added. Each declares what it
reads and writes (`Access`); consecutive systems that do not conflict form a stage, and a
stage's systems run at once on the job system. Structural changes go through each
system's own queue (`context.commands()`: destroy, add, remove, re-parent, spawn),
applied in system order when its stage ends, so results are the same with or without
threads (ADR 0010, 0011). A headless run uses only the first three phases.

Systems talk through components, resources and **events**: `Events<T>` queues in which
every reader sees every event once. Frame queues turn over at the start of each frame,
tick queues at the end of each tick, so the simulation never misses input sent in a
frame that ran no tick (ADR 0011).

On the GPU the same idea holds: a frame is a **render graph** (ADR 0040), a list of passes
that say what they do with each image and buffer. The barriers between them, which of them
run, and the images made only for them follow from that. A pass records no barriers for what
it declared.

The loop itself runs on the main thread: an accumulator loop ("Fix Your Timestep"), with
systems spreading onto the job system's workers within a phase. Because the boundary is
already in place, moving the simulation onto its own thread later is a small change
rather than a rewrite.

**Time warp:** up to x4 the clock runs more ticks; beyond that each tick spans a whole
number of normal tick lengths. Systems get both lengths (`dt`, `normal_dt`). Analytic motion
is exact at any `dt`; stepped motion splits it, and gravity switches to its
`warp_integrator` when that would take too many steps. What cannot take a longer tick sets a
`WarpLimit`, and the clock runs at the scale that fits (ADR 0024).

---

## 4. Data model: standalone data containers

### 4.1 Three kinds of data

| Kind | Mutable? | Lives in | Example |
|---|---|---|---|
| **Definition** (`*Def`) | No, shared | Asset file (JSON → cooked binary) | `CelestialBodyDef`, `ShipDef`, `ThrusterDef`, `MaterialDef`, `IntegratorDef` |
| **Component** | Yes, per entity | ECS storage | `SimPosition`, `SimVelocity`, `Mass`, `FuelTank`, `DefLink<ShipDef>` |
| **Snapshot** | No (once published) | Ring/triple buffer, replay file | `SimSnapshot` (time + SoA arrays of body states) |

A **Scenario** is itself a definition (`sim::ScenarioDef`; ADR 0025): a world, as in a world
file, and how to run it: its duration, its tick, and what to record. Bodies are prefabs,
started on orbits given as elements (`plato.InitialOrbit`). The sandbox and the headless
`simrun` CLI load the same scenario files; `simrun` skips the components only the sandbox
needs, such as its models.

### 4.2 Example: definition assets

`assets/bodies/earth.def.json` (planned: today the bodies are prefabs,
`assets/bodies/earth.prefab.json`, with a gm and a radius)
```json
{
  "$type": "plato.CelestialBodyDef@1",
  "$id": "body.earth",
  "gm": 3.986004418e14,
  "radius": 6.371e6,
  "j2": 1.08263e-3,
  "rotation_period": 86164.0905,
  "visual": "mat.earth_lowpoly"
}
```

`assets/scenarios/sun_earth_moon.scenario.json` (abridged; the sandbox's models and trails
left out)
```json
{
  "$type": "plato.Scenario@1",
  "$id": "scenarios.sun_earth_moon",
  "duration": 31557600,
  "tick": 3600,
  "record": { "every": 86400, "bodies": ["Earth", "Moon"], "relative_to": "Sun",
              "systems": ["solar system"] },
  "world": { "entities": [ {
    "name": "solar system",
    "components": {
      "plato.Transform": {}, "plato.ReferenceFrame": { "extent": 1e12 },
      "plato.GravitySystem": { "integrator": { "method": "yoshida4", "max_step": 600 },
                               "warp_integrator": { "method": "yoshida4", "max_step": 3600 } },
      "plato.GravityProbe": { "every_s": 3600 }
    },
    "children": [
      { "prefab": "body.sun", "components": { "plato.GravityAffected": {} } },
      { "prefab": "body.earth", "components": { "plato.GravityAffected": {},
          "plato.InitialOrbit": { "around": "Sun",
            "elements": { "semi_major_axis": 1.495978707e11, "eccentricity": 0.0167086 } } } },
      { "prefab": "body.moon", "components": { "plato.GravityAffected": {},
          "plato.InitialOrbit": { "around": "Earth",
            "elements": { "semi_major_axis": 3.84399e8, "eccentricity": 0.0549 } } } }
    ] } ] }
}
```

### 4.3 Example: the C++ side

```cpp
// Definition: immutable, shared, loaded through the asset system. Its AssetId is the
// file's "$id", known to its handle: the struct holds only the data.
struct CelestialBodyDef {
    double               gm;              // m^3 / s^2
    double               radius;          // m
    double               j2;
    double               rotation_period; // s
    AssetRef<MaterialDef> visual;         // render-side data, opaque to sim
};

// Components: plain per-entity state. No methods with side effects, no pointers.
struct SimPosition   { glm::dvec3 value; };  // m, relative to owning frame
struct SimVelocity   { glm::dvec3 value; };  // m/s
struct GravitySource { double gm; };
struct FrameParent   { Entity frame; };

// System: behavior is a free function over data.
void accumulate_gravity(entt::registry& reg, const GravityParams& p);
void integrate(entt::registry& reg, const IntegratorDef& integ, double dt);
```

Rules for definitions:
- Every definition type is registered with `reflect`. That one registration provides JSON
  load/save, the binary format, the ImGui inspector and diffing.
- Every file carries `$type` with a schema version. Loading an old version runs a migration
  function, so asset files never silently break.
- Every file carries its name as `$id`. Keys starting with `$` are the file's header, never
  the type's members. Code asks for assets by ID, never by path, so files can move.
- A definition checks its own values in `Result<> validate() const`. Every load and reload
  runs it, so a bad edit is refused instead of reaching the simulation.
- Reading is strict: an unknown key or a short vector is an error with the file's line and
  column. A missing key keeps the member's default, so adding a defaulted member needs no
  new version. Renaming, removing or re-meaning one does (ADR 0008).
- Definitions reference each other by `AssetId` (a readable string, hashed to 64 bits at cook time).
  They never embed each other.
- Render-only data (materials, meshes) is referenced *from* definitions but never read by `sim`.

### 4.4 Worlds and prefabs

A world file is the entities of a world, with components by type name and children nested
inside their parents. A prefab is one entity and its children, spawned many times. Both
are assets (ADR 0010):

`assets/sandbox/scene.world.json`
```json
{
  "$type": "plato.World@1",
  "$id": "sandbox.scene",
  "types": { "sandbox.Spin": 1 },
  "entities": [
    { "prefab": "sandbox.prefabs.ship",
      "components": { "plato.Transform": { "position": [0, -6, 0] } } },
    { "name": "cube",
      "components": { "plato.Transform": {}, "sandbox.Spin": { "angular_velocity": [0.3, 0.8, 0.15] } },
      "children": [ { "name": "moon", "components": { "plato.Transform": { "position": [2.6, 0, 0] } } } ] }
  ]
}
```

- `types` gives the schema version each component was written at; a type left out is
  current. Old values are migrated on load.
- An entity with a `prefab` starts as the prefab, then its own components replace the
  prefab's whole, and its own children follow the prefab's.
- Only components listed in `ecs::ComponentTypes` are saved. Derived state (world
  transforms, the hierarchy links) is rebuilt, never written.
- Spawning is all or nothing, and an error names the entity's path in the file.
- Saving is a snapshot that loads back exactly: save → load → save gives the same file,
  and a resumed simulation matches one that never stopped.

The inspector (`ui::Inspector`, ADR 0012) edits both kinds of data while the engine
runs, with widgets generated from each type's reflected fields: components in place
(an edit that fails the type's `validate()` is undone), definitions as a copy that is
published like a hot reload and can be saved back to its file. A newly registered type
needs no UI code to be inspected.

Meshes follow the same split (ADR 0013): a `plato.Shape` definition names a generator
and its parameters (`"kind": "asteroid"`, a seed, roughness, craters), and the mesh is
built from it on the CPU (`geometry::generate`) and uploaded. The mesh is runtime state,
the shape is the data: edit the file or the shape in the inspector and the mesh is
generated again. Materials work the same way (ADR 0014): a `plato.Material` names a
shading model (unlit, lambert, Blinn-Phong, PBR) and its parameters, the renderer turns
it into a material handle instances use, and a reload updates it in place.

Meshes made in other tools are definitions as well (ADR 0018): a `plato.ImportedMesh`
names a glTF file and how to bring it in (scale, up axis, flat shading, simplification).
The cooker (`plato-cook`, run by the build) imports it, welds, simplifies and optimises
it with meshoptimizer, and writes a compressed `.pmesh` keyed by a hash of the settings
and the source bytes; programs load the cooked file, cook it first if it is stale, and
cook and swap it again when a source file changes.

Textures go the same way (ADR 0044): a `plato.Texture` names a picture and says what is in it,
the cooker writes a `.ktx2` file, and materials name textures by asset. All textures are in one
table, which shaders index by the numbers that materials hold.

A mesh is cooked with its meshlets, its coarser levels of detail, and what moves it: joints and
clips. The renderer picks a level per instance, by how many pixels its error covers. An
instance with joints has its vertices moved by a compute shader first; everything after that
reads them like any others.

A scene's look is a definition too (ADR 0017): a `plato.Environment` holds the sun,
fill and ambient light, the shadow settings and the sky (nebula, galactic band, the
stars' seed and count, the sun's disc), and the film the scene is seen on. The renderer
keeps what is expensive to make from it, the shadow cascades' maps, the baked sky cube with
the light it gives, and the generated stars, and makes them again only when the settings they
come from change.

The scene is drawn as light, with no upper end (ADR 0041). The film pass then makes the
picture: bloom, exposure, a tone curve. So a shader that gives off light says how much,
and never how bright it should look on the screen.

What is around is a `SpaceView` in the frame's view (ADR 0043): the sun and the planets and
moons as balls, air, rings, nebulae and plumes. How much sunlight reaches a point is one
function in the shaders, which everything lit asks. What lies between things is drawn after
the opaque things, as far as their depth goes, and before the transparent ones.

Which parts of meshes are drawn is the GPU's choice (ADR 0042). The CPU lists the instances
and writes their places; compute shaders ask about each meshlet of theirs and write the draws.
Passes draw what was written, by indirect commands, and shaders find an instance's vertices and
material by address. So nothing is bound per mesh, and the order of the draws is always that of
the list.

Debug drawing is the exception to keeping state: `render::DebugDraw` (ADR 0015) is
immediate mode. Systems add lines, arrows, spheres, grids and trails in world-space
doubles each frame; the renderer draws them camera-relative onto the finished picture and
the list is cleared. Trails are the one thing kept, by whoever moves (`render::Trail`).

A camera that crosses many scales follows `render/camera_path.hpp` (ADR 0038): the logarithm
of its distance is smooth in time, and it is measured from whatever is nearer. The sandbox's
tours (`sandbox.Tour`) are files that use it.

### 4.5 Core data structures

| Structure | Used for | Phase |
|---|---|---|
| Generational handle pool / slot map | GPU resources, assets, anything referenced across systems | 0 |
| Linear (frame) arena, pool allocator | Per-frame scratch, fixed-size objects | 0 |
| Ring buffer, triple buffer | Frames in flight; sim→render snapshot handoff | 0–1 |
| Sparse set (EnTT) | Component storage | 2 |
| Command buffer (deferred ops) | Structural ECS changes during iteration; undo/redo | 2 |
| SoA body arrays (`x[], y[], z[], vx[]…`) | N-body hot loops, SIMD, GPU upload | 4 |
| Conic path (`sim::ConicPath`: solved segments, each about one body) | Coasting craft and their prediction lines (ADR 0023) | 4 |
| Timeline buffer (time-indexed samples) | Replay, probes | 4 |
| Reference-frame tree (`sim::FrameTree`, frames as entities) | Barycentric → body-inertial → body-fixed → ship-local (ADR 0019) | 4 |
| Chunk hash map (`ivec3 → Chunk`) + palette compression | Voxel bodies (`voxel::VoxelVolume`, ADR 0016) | 3 |
| Meshlets in a buffer heap (`rhi::BufferHeap`), depth pyramid | Render culling on the GPU (ADR 0042); Jolt has its own BVH for collision | 7 |
| Texture table (`rhi::TextureTable`) | Every texture in one descriptor set, by number (ADR 0044) | 7 |
| Joint tree and clips (`geometry::Rig`) | Meshes that bend and move (ADR 0044) | 7 |
| Octree (Barnes–Hut; ADR 0033) | O(N log N) gravity | 6 |
| GPU particle buffers (ADR 0034) | 10⁵–10⁶ particles, stepped and drawn without leaving the GPU | 6 |
| Spatial hash grid | Particle neighbor search (SPH, collisions) | 6–8 |
| Quadtree on a cube-sphere (`terrain::PatchTree`, ADR 0035) | Planet terrain LOD | 6 |
| Sparse voxel octree (`geometry::Octree`) | Voxel bodies drawn without triangles, with their levels of detail (ADR 0045) | 7 |

---

## 5. Precision and scale

| Value type | Precision at 10 km | at 1 AU (1.5×10¹¹ m) | at 1 light-year |
|---|---|---|---|
| `float` | ~1 mm | ~16 km ❌ | useless |
| `double` | ~2 pm | ~30 µm | ~2 m |

Consequences:
- Simulation positions are `glm::dvec3`, and Jolt is built with `JPH_DOUBLE_PRECISION`.
- Rendering uses **camera-relative** coordinates: `(float)(object_pos_d − camera_pos_d)`.
  The GPU never sees an absolute world position.
- Depth uses **reverse-Z with an infinite far plane** from day one (32-bit float depth;
  ADR 0005). It tells surfaces apart from 1 mm to 1 AU in one picture, so there is no
  logarithmic depth or second frustum (ADR 0036). Leave 10⁻⁵ of the distance between
  surfaces that nearly touch.
- A mesh's vertices are placed about its middle first, and the camera's offset is added last,
  in two floats: beside a large mesh nothing jitters (ADR 0036).
- The view matrix carries rotation only; the sky background uses view directions only.
  Neither ever sees a position.
- Interstellar distances need the **reference-frame tree** (ADR 0019): positions are stored
  relative to the nearest frame (a star system), never to one galactic origin. An entity with
  a `plato.ReferenceFrame` starts a frame (`ecs::FrameOrigin`): its descendants' world
  transforms are relative to it. Values move between frames through their nearest common
  ancestor (`sim::FrameTree`), never through the root.
- The **floating origin** is the camera's frame: the camera lives in a frame and moves into
  whichever one it flies within, and everything is placed in that frame before it is drawn.
  The sky is fixed to the root's axes (`FrameView::sky_orientation`), so on a turning planet
  the ground is still and the sky turns.

---

## 6. Libraries

The core stack (C++, SDL3, Vulkan, Jolt Physics, GLM), plus the libraries below. Each one is
resolved with `find_package` (vcpkg or system packages) and otherwise downloaded with
FetchContent. See [decision 0001](decisions/0001-build-and-dependencies.md).

| Area | Library | Why |
|---|---|---|
| Build | **CMake + presets**, **vcpkg** | Repeatable builds on Windows and Linux |
| Vulkan setup | **volk**, **vk-bootstrap**, **VulkanMemoryAllocator (VMA)** | Function loading, less instance/device boilerplate, sane GPU memory |
| Shaders | **Slang** + **SPIRV-Reflect** | Modern shading language, modules, reflection for descriptor layouts (ADR 0004) |
| ECS | **EnTT** (alternative: flecs) | Fast sparse-set ECS. Its views keep systems as plain functions |
| Serialization | **glaze** (JSON + binary) | Compile-time reflection of aggregates means almost no boilerplate |
| Tools UI | **Dear ImGui** (docking), **ImGuizmo**, **ImPlot** | Debug UI, gizmos, live plots of energy drift and orbits |
| Logging | in-house `plato::log` (`std::format`) | Keeps `core` free of dependencies; sinks for console and file |
| Profiling | **Tracy**, **RenderDoc**, Vulkan validation layers | CPU and GPU profiling, frame capture |
| Testing | **doctest** | Unit tests and physics truth tests; header-only, fast to compile |
| Jobs | **enkiTS**, behind `plato::JobSystem` (Jolt gets an adapter) | Parallel systems, asset loads, later meshing and N-body (ADR 0011) |
| Meshes | **fastgltf** (in `cook`), **meshoptimizer** (in `geometry`) | glTF import; welding, cache and fetch order, simplification, the `.pmesh` codecs (ADR 0018), meshlets (ADR 0042), levels of detail (ADR 0044) |
| Textures | **Basis Universal** (encoder in `cook`, transcoder in `texture`) | Read PNG and JPEG, write compressed KTX2 files, turn them into what the GPU reads (ADR 0044) |
| Noise | Plato's own gradient noise and fBm (`core/noise.hpp`, deterministic, double); **FastNoise2** (SIMD, in `voxel`) | Shapes, where determinism counts (ADR 0013); voxel bodies and later planet surfaces, where speed counts (ADR 0016) |
| Hot reload | Plato's own polling `FileWatcher` (core); **efsw** if polling stops scaling | Watch files, reload assets and shaders |
| Random | **PCG** (PCG32, written out in `core/random.hpp`) | Small, fast, seedable, reproducible on every platform |
| Audio | **miniaudio** (or SDL3 audio) | Simple, embeddable |
| Astronomy data | **CSPICE** (in `astro`; JPL's DE440), fetched and built by CMake; **HYG** (stars, CC BY-SA 4.0) | Real solar-system positions and night sky. UTC and TDB are Plato's own (ADR 0037) |
| Scripting (later) | **Lua + sol2** | Gameplay scripts that only read and write components |
| Game UI (later) | **RmlUi** | HTML/CSS-like in-game UI |

Compiler baseline: **C++23** (GCC 14+, Clang 19+, MSVC 17.10+), 64-bit only. Avoid C++20
*modules* for now; build tooling support is still uneven.

---

## 7. Gotchas worth deciding on day one

- **GLM for Vulkan:** define `GLM_FORCE_DEPTH_ZERO_TO_ONE` and `GLM_FORCE_RADIANS`, and handle the
  Vulkan clip-space Y flip in one place (the projection matrix).
- **Jolt double precision** must be set identically for Jolt and the engine (same `JPH_*` defines),
  or you get ODR violations that crash in confusing ways. So Jolt is linked privately by
  `plato::physics` and no public header includes it (ADR 0026). On MinGW, Jolt keeps to SSE4.2,
  because GCC there cannot align the stack for AVX's 256-bit values.
- **Jolt's gravity is uniform.** Set it to zero and apply gravity yourself as per-body forces
  from `sim`, so Jolt bodies feel the same N-body field as everything else. Each space is a
  bubble falling with its frame: its own sources pull in full, the rest as tides (ADR 0027).
- **No `thread_local` with a destructor.** MinGW's GCC frees a thread's `thread_local` storage
  before running the destructors in it, so a `thread_local std::vector` corrupts the heap when its
  thread exits, now and then. Use a local, or one per job-system thread, owned by whoever owns the
  jobs. A `thread_local` that is trivially destructible is fine.
- **Coordinate convention:** right-handed and Y-up, as glTF is. Astronomy data is usually Z-up
  (ecliptic/equatorial): convert at import time, never at runtime. A vector (x, y, z) becomes
  (x, z, -y); orbital elements need no change, being measured from the frame's x-z plane (ADR 0023).
- **Units:** SI everywhere inside the engine. Use helper literals (`1.0_km`, `1.0_AU`, `1.0_day`)
  for readability, but never store anything in non-SI units.
