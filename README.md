# Plato Engine

A simulation-first C++ engine for space and sci-fi environments: Newtonian and N-body
physics at the core, with rendering as an observer of the simulation.

> *The simulation is the Form; the rendered image is the shadow on the cave wall.*

- [Architecture](docs/ARCHITECTURE.md): design rules, module layout, data model
- [Roadmap](docs/ROADMAP.md): phases and milestones
- [Decisions](docs/decisions/): architecture decision records

## Building

Requirements: CMake ≥ 3.28, Ninja, and a C++23 compiler (GCC 14+, Clang 19+ or MSVC 17.10+).
Dependencies (GLM, SDL3, Vulkan-Headers, volk, vk-bootstrap, VMA, SPIRV-Reflect, EnTT, glaze,
Jolt Physics, FastNoise2, meshoptimizer, fastgltf with simdjson and simdutf, Dear ImGui, ImPlot, doctest, and
Tracy for profiling builds) are downloaded
automatically on first configure, which takes a few minutes because SDL3 is built from source.
If `VCPKG_ROOT` is set, you can use the `vcpkg-*` presets instead.

Running needs a GPU and driver with Vulkan 1.3. Install the
[Vulkan SDK](https://vulkan.lunarg.com) for two things: the validation layers, which Debug
builds turn on, and the Slang shader compiler (`slangc`), which the build uses to compile
shaders to SPIR-V. Without the SDK everything still builds (Vulkan is loaded at run time), but
shaders are skipped with a warning and the renderer falls back to a plain clear colour.

On Linux, SDL needs the usual windowing development packages for real windows
(`libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev libxkbcommon-dev
libwayland-dev wayland-protocols libdecor-0-dev`); without them it still builds, headless.

```powershell
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

Executables are written to `build/<preset>/bin/`, compiled shaders to `build/<preset>/bin/shaders/`.

### Imported meshes and the cooker

Models made in other tools come in as glTF 2.0 (`.gltf` or `.glb`). Each has a
`plato.ImportedMesh` definition beside it (`assets/sandbox/models/station.mesh.json`)
that names the file and how to bring it in: `scale`, `up` (`"y"` or `"z"`), `center`,
`flat`, `color`, `simplify`, `levels` (of detail, at most) and `animated` (keep its joints and
clips). The build runs `plato-cook`, which imports, welds, optimises
and compresses each into `build/<preset>/bin/cooked/<asset>.pmesh`, skipping those whose
settings and source bytes have not changed (ADR 0018). Run it yourself with
`plato-cook [--root DIR] [--out DIR] [--force] [--check]`; `--check` writes nothing and
exits 1 if anything is stale.

The sandbox cooks a missing or stale mesh before loading it, and with hot reload
re-exporting the `.glb` (or editing its definition) cooks it and swaps it in while it
runs. `--cooked-only` loads the cooked files as they are, as a shipped program would.

Textures are cooked too (ADR 0044). A `plato.Texture` definition names a `.png` or `.jpg` and says
what is in it: `"color"`, `"normal"` or `"data"` (occlusion, roughness and metallic in red, green
and blue). It becomes `bin/cooked/<asset>.ktx2`, and materials name it: `base_color_texture`,
`normal_texture`, `surface_texture`, `emissive_texture`. The first configure downloads the library
that does this, [Basis Universal](https://github.com/BinomialLLC/basis_universal) (13 MB, once for
all presets).

### Scenarios and `simrun`

A scenario (`assets/scenarios/sun_earth_moon.scenario.json`) is a world and how to run it:
how long, in what ticks, and what to record. Bodies come from prefabs in `assets/bodies/`
and start on orbits given as elements (`plato.InitialOrbit`; ADR 0025). `simrun` runs one
without a window:

```powershell
build\release\bin\simrun.exe assets\scenarios\sun_earth_moon.scenario.json --out run.csv
```

It writes the recorded bodies' states and the drift of each gravity system as CSV, one row
per `record.every`, and prints the worst drift and a hash of the final state: two runs that
agree bit for bit have the same hash. `--duration S` runs another length, `--no-parallel`
runs on one thread (the same bits), `--threads N`, `--assets DIR`, `--quiet`, and
`--theta X` sets the Barnes-Hut opening angle (0: the direct sum). Components it
does not simulate, such as the sandbox's models, are skipped and named. The sandbox shows
the same file: `sandbox --scenario assets\scenarios\sun_earth_moon.scenario.json
--camera-frame "solar system" --time-scale 1048576` (F4 for the energy graph).

`assets/scenarios/cluster_collision.scenario.json` is two star clusters of 10,000 bodies in
all, colliding under Barnes-Hut gravity (ADR 0033): `sandbox --scenario
assets\scenarios\cluster_collision.scenario.json --camera-frame clusters`.

Two scenarios are for the GPU (ADR 0034), so only the sandbox moves their particles:

- `galaxy_collision.scenario.json`: 136,000 particles in two galaxies, with
  `--camera-frame galaxies` and, to see it sooner, `--time-scale 3`.
- `planet_rings.scenario.json`: a million in a planet's ring, where a moon clears a gap and
  raises wakes, with `--camera-frame "ringed system" --time-scale 36000`.

`planet_terrain.scenario.json` is an Earth-sized planet and its moon with ground (ADR 0035),
from orbit down to standing on it. `--over LAT,LON,ALT[,HEADING[,PITCH]]` starts the camera
above a place, in degrees and metres; hold the right mouse button to fly from there:

```powershell
build\release\bin\sandbox.exe --scenario assets\scenarios\planet_terrain.scenario.json --camera-frame "Terra's ground" --over 33,118,1500,60,-12
```

`--camera-frame Selene --over 60,180,5000,0,-15` is the moon. The ground comes from
`assets/terrain/*.terrain.json`: edit one while the sandbox runs and the planet is made
again.

`landing.scenario.json` shows that ground being solid (ADR 0039). A lander comes down on the
moon by itself, beside a heap of crates, and more crates tumble down a hill on the planet:

```powershell
build\release\bin\sandbox.exe --scenario assets\scenarios\landing.scenario.json --camera-frame Selene --over 8.53315,30.1202,6,50,-4
```

To land it yourself, give `--pilot lander` in place of the two camera options: the stats panel's
Rigid bodies section has the height over the ground and the speed towards it.

`ringed_planet.scenario.json` gives that planet air and rings (ADR 0043), and
`nebula.scenario.json` is a cloud of gas and dust twenty light years across:

```powershell
build\release\bin\sandbox.exe --scenario assets\scenarios\ringed_planet.scenario.json --camera-frame Terra --eye 1.6e7,9e6,2.2e7,0,0,0 --no-debug-draw
```

```powershell
build\release\bin\sandbox.exe --scenario assets\scenarios\nebula.scenario.json --camera-frame "deep space" --eye 0,3e16,2.2e17,0,0,0 --no-debug-draw
```

`ship_in_orbit.scenario.json` is a high-resolution ship over that planet, with textures, levels of
detail and a boom that moves (ADR 0044). This flies round it, in 50 seconds:

```powershell
build\release\bin\sandbox.exe --tour sandbox.tours.ship_in_orbit
```

`python tools/models/make_explorer.py assets/sandbox/models/explorer` makes the ship and its
textures (it needs numpy and Pillow, and takes about 40 seconds).

`depth_range.scenario.json` tests drawing from 1 mm to 1 AU in one picture (ADR 0036): a red
plate behind every green one, and no red may show.

```powershell
build\release\bin\sandbox.exe --scenario assets\scenarios\depth_range.scenario.json --camera-frame bench --eye 0,0,0,0,0,-1 --no-debug-draw
```

`python tools/scenes/check_depth_range.py` takes its pictures and counts the wrong pixels (it
needs a GPU, numpy and Pillow).

`materials.scenario.json` shows what light does on materials (ADR 0041): gold and plastic spheres
from smooth to rough, under a sun and a bright nebula, with automatic exposure.

```powershell
build\release\bin\sandbox.exe --scenario assets\scenarios\materials.scenario.json --eye 0,0,6,0,0,0 --no-debug-draw
```

In `white_room.scenario.json` the same spheres are white and the light is the same from
everywhere, so none of them may be seen: `python tools/scenes/check_materials.py` checks that.

`real_solar_system.scenario.json` is the Sun, the planets, the Moon and Pluto where they are on
a date, under the real stars (ADR 0037). `--date` picks the date, in UTC or `now`, from 1849 to
2150; `simrun` takes it too:

```powershell
build\release\bin\sandbox.exe --scenario assets\scenarios\real_solar_system.scenario.json --date now --camera-frame Earth --eye 24e6,12e6,-15e6,0,0,0
```

This is the solar eclipse of 21 August 2017, seen from Kentucky:

```powershell
build\release\bin\sandbox.exe --scenario assets\scenarios\real_solar_system.scenario.json --date 2017-08-21T18:26:40Z --camera-frame "Earth's ground" --eye 206941,3831559,5085985,-100387564,209523370,978518892 --no-debug-draw
```

The Moon's shadow on the Earth on 12 August 2026, and the Moon half in the Earth's on 3 March
2026 (ADR 0043):

```powershell
build\release\bin\sandbox.exe --scenario assets\scenarios\real_solar_system.scenario.json --date 2026-08-12T17:45:51Z --camera-frame "Earth's ground" --eye 4.9e6,11.8e6,2.3e6,0,0,0 --no-debug-draw
```

```powershell
build\release\bin\sandbox.exe --scenario assets\scenarios\real_solar_system.scenario.json --date 2026-03-03T10:30:00Z --camera-frame "Moon's ground" --eye 7e6,0,0,0,0,0 --no-debug-draw
```

Its data is not in the repository. The first configure downloads it (77 MB, once for all
presets) into `build/downloads`: the CSPICE library and the DE440 ephemeris, by NASA's
[NAIF](https://naif.jpl.nasa.gov) at JPL. The stars are in the repository, in `assets/sky/`:
they come from the [HYG database](https://github.com/astronexus/HYG-Database) by David Nash and
are licensed [CC BY-SA 4.0](assets/sky/LICENSE.md).

### The tour: from a cockpit to the galaxies

```powershell
build\release\bin\sandbox.exe --tour
```

It starts in a cockpit 400 km over the Earth, today, and zooms out past the Moon's orbit to
the whole solar system; then two galaxies collide (ADR 0038). It takes 100 seconds. `J` starts it
from any scene, `P` pauses it, and the right mouse button takes the camera over. `--date` picks
another day, and `--tour-from S` starts S seconds in. The Earth's place, size and turning are
real; its continents are invented.

A tour is a file, `assets/sandbox/tours/*.tour.json`: scenarios, and for each the camera's
stops, with the frame to look at, the distance, the direction and the speed of time.
`tools/scenes/make_cockpit_tour.py` makes this one, with its ship and its scenario.

`python tools/scenes/check_tour_jitter.py` looks for jitter all along it, in pictures from the
GPU (it needs Pillow, and takes about 25 seconds).

### Shader hot reload

Shaders are written in [Slang](https://shader-slang.org) (`engine/render/shaders/`, shared
modules in `shaders/lib/`). While the sandbox runs, edit one and save: it is recompiled in the
background with the build's own command and swapped in within a second. A compile error is
logged with the compiler's message and the previous shader keeps drawing. Recompiled shaders
go to `bin/shaders/hot/`; the next build brings `bin/shaders/` up to date.

### Profiling and frame capture

- **Stats panel:** the sandbox shows frame times, GPU time per pass, GPU memory per heap,
  the renderer's counters, and every system's time with a switch to turn it off (F1
  hides it).
- **Lighting and sky:** the stats panel switches shadows and colours each shadow cascade,
  and counts the cascades, shadow casters and stars. The sun, shadows, sky and film (exposure,
  tone curve, bloom; ADR 0041) come from
  `assets/sandbox/environment.env.json` (ADR 0017); edit it, or the definition in the
  inspector, while the sandbox runs.
- **Culling:** the GPU leaves out the parts of meshes that are outside the view, facing away or
  hidden (ADR 0042). The stats panel counts them, and has a switch for each; the picture is the
  same without.
- **Levels of detail:** far meshes are drawn with fewer triangles, off by no more than a pixel
  (ADR 0044). The stats panel has a slider for how many pixels, and counts the instances that are
  drawn coarser; `--no-lods` draws everything in full.
- **Rays:** on a GPU with ray queries, the stats panel's Lighting and sky section switches the
  sun's shadows and reflections to traced rays, and sets how many each pixel gets (ADR 0045).
  `--rays all` starts with both.
- **Voxels as octrees:** the voxel section's "draw as octrees" draws the voxel bodies without
  triangles (ADR 0045); they can be carved all the same. `--voxels octrees` starts that way.
- **Space effects:** air, rings, nebulae and plumes are definitions (`assets/atmospheres/`,
  `assets/rings/`, `assets/nebulae/`, `assets/sandbox/craft/*.plume.json`; ADR 0043): edit one
  while the sandbox runs. The stats panel has a switch for all of them.
- **Reference frames:** the stats panel's Camera section shows the camera's frame and
  jumps it to any other (the far moon, its turning surface, a station a light-year out);
  flying within a frame's extent moves the camera into it (ADR 0019).
- **Orbit lab:** five bodies fly one eccentric orbit, each with another integrator, at one
  coarse step, drawn over the exact ellipse; the stats panel's Orbit lab section changes
  the step and eccentricity and compares steps, evaluations and energy error (ADR 0020).
  `--camera-frame "orbit lab"` starts there.
- **Star cluster:** 512 stars pull each other (direct N-body, SSE2 across jobs), some
  leaving trails; the stats panel's Gravity section shows the steps and pairs a tick
  (ADR 0021). `--camera-frame "star cluster"` starts there.
- **Orbits:** a planet, its moon and a relay on rails, and a courier coasting between the
  two on patched conics. Debug drawing shows the orbits, the moon's sphere of influence, the
  Lagrange points (green: stable) and where the courier will go; the stats panel's Orbits
  section says what it meets next and has buttons to burn (ADR 0023).
  `--camera-frame planet` or `--camera-frame "planet's moon"` starts there.
- **Debris round the planet:** six crates in Jolt go round the planet on tilted orbits,
  pulled by the `sim` field, and two let go above it land on its surface (ADR 0027).
- **Rigid body lab:** a cannonball breaks through a wall of crates, and a slab spun about
  its middle axis tumbles over and back (the tennis-racket flip), all in Jolt Physics. The
  stats panel's Rigid bodies section shows the bodies, how many are awake, and each space's
  momentum and energy (ADR 0026). `--camera-frame "rigid body lab"` starts there.
- **Shuttle:** a craft in the lab with a main engine, 24 RCS thrusters, reaction wheels and
  flight assist; its fuel burns down as Tsiolkovsky says, and firing thrusters show plumes.
  Tab flies it (ADR 0028).
- **Collisions:** the voxel asteroids are solid, their colliders rebuilt as they are carved.
  Fly the shuttle into the small one in the lab and the impact carves a crater by the rock's
  strength, throws debris out of it and dents the shuttle's hull; the stats panel counts
  the impacts (ADR 0029).
- **On rails and off:** a voxel moonlet, the relay and the courier go round the planet on
  their rails, and become rigid bodies when the camera or the shuttle comes within 250 m.
  Beyond 350 m they go back on their rails, on the orbit physics left them on. The stats
  panel's Rigid bodies section counts the switches (ADR 0030).
- **Joints and docking:** a station of two modules sits in the rigid body lab, with a solar
  panel rocking on a sprung hinge and a buoy on a 12 m line. A supply pod drifts in and docks
  with its arm. Fly the shuttle's nose into the core's port, slowly, to dock; U undocks.
  The tug is a craft of three parts held by joints that a hard crash breaks (ADR 0031).
- **Across frames:** a body that flies out of its frame goes on in the next one, and the
  camera following a craft goes with it. Fly the shuttle out of the rigid body lab to the
  planet, and its moonlet leaves its rails as you come near: hit it, or carve it with the
  mouse (ADR 0032).
- **Time warp:** `[` and `]` go from 1/16 to about a million times real time, and `\` back
  to normal. High warp makes ticks longer, not less exact; what cannot keep up (the star
  cluster, above about x336) holds it back, and the stats panel's Simulation section says
  so. Switch Gravity off in its World section to go faster (ADR 0024). `--time-scale X` starts at X.
- **Diagnostics (F4):** live graphs of how far each probed gravity system's energy, momentum
  and angular momentum have drifted (`plato.GravityProbe`), and of the orbit lab's energy
  errors, integrator by integrator (ADR 0022). `--diagnostics` opens it at start. Export the
  samples as CSV from there, or at exit with `--probe-csv FILE`, which also works
  `--headless`.
- **Screenshots:** F12 saves the frame as a PNG in `bin/screenshots/`;
  `--screenshot FILE` saves one near the end of a `--frames N` run (frame 120 otherwise).
- **Debug drawing (F3):** a grid, the ship's velocity and acceleration, trails, orbits,
  bounding spheres and axes, switched in the stats panel; the inspector's selection is outlined
  over everything. Engine code draws with `render::DebugDraw` (ADR 0015).
- **Inspector (F2):** every entity, as a tree, with its components' fields; every loaded
  definition, edited as a copy and applied or saved to its file. "Save over the scene
  file" in the stats panel writes the running world back to `scene.world.json`.
- **Tracy (CPU):** build the `relwithdebinfo` preset, run the sandbox, and connect the
  [Tracy profiler](https://github.com/wolfpld/tracy) **v0.15.0** (client and profiler
  versions must match). The client records only while a profiler is connected and listens
  on localhost only. Other presets compile the zones out.
- **RenderDoc (GPU):** launch the sandbox from RenderDoc and capture a frame. Each pass
  (`Uploads`, `Sky bake`, `Sky light`, `Shadows`, `Scene`, `Bloom`, `Light meter`, `Film`,
  `Debug lines`, `Overlay`, `Capture`) and each part of the scene
  (`Sky`, `Terrain`, `Meshes`, ...) is a labelled region, and every buffer, image and pipeline
  has a debug name.

### Sandbox controls

| Input | Does |
|---|---|
| Hold right mouse | Fly the camera: mouse looks, WASD moves, Q/E down/up, Shift faster, wheel changes speed |
| Gamepad right stick | Look |
| WASD / left stick | Thrust the ship (when not flying the camera) |
| Space, R | Boost, reset the ship |
| Tab | Fly the shuttle, then the tug, then the ship again: WASD forward, back and sideways, Space/Left Ctrl up/down, arrows pitch and yaw, Q/E roll, T holds its velocity, U undocks |
| F | Camera follows the ship (or the shuttle, while flying it) |
| J | Start the tour from a cockpit to the galaxies; the right mouse button ends it |
| F1 | Show or hide the stats panel |
| F2 | Show or hide the inspector: edit any entity's components or any loaded definition |
| F3 | Debug drawing on or off (what it shows: the stats panel) |
| F4 | Show or hide the Diagnostics window: energy and momentum drift |
| F12 | Save a screenshot (`bin/screenshots/`) |
| Left click | Carve the voxel asteroid where the mouse points (the screen's centre while flying) |
| Middle click, G | Build on the voxel asteroid, with the type under the mouse |
| P, `.`, `[` `]`, `\` | Pause, single step, time warp slower and faster, normal speed |
| V, Esc | Toggle vsync, quit |

| Preset | Use |
|---|---|
| `debug` | Day-to-day development; asserts on |
| `relwithdebinfo` | Profiling: optimized, with debug info and the Tracy client |
| `release` | Shipping builds |
| `vcpkg-debug`, `vcpkg-release` | Same, using vcpkg packages |

## Formatting

```powershell
uvx --from clang-format==18.1.8 clang-format -i (Get-ChildItem engine,apps,tests -Recurse -Include *.hpp,*.cpp).FullName
```

## Layout

```
engine/core/   logging, asserts, Result<T>, math, SI units, IDs, file I/O, file watcher,
               allocators (arena, pool), containers (SlotMap, RingBuffer, TripleBuffer,
               ThinnedHistory),
               job system (enkiTS: parallel_for, background jobs)
engine/platform/  SDL3 layer: window, events, input state, input actions, running processes
engine/runtime/   main loop: fixed-step simulation, interpolated render, headless mode
engine/reflect/   type registry (glaze): JSON definition files with "$type": "name@version",
                  schema migrations, a binary form (BEVE), field access by name
engine/assets/    asset registry: definitions found by "$id", loaded as background jobs,
                  shared through counted handles, hot reloaded when their files change
engine/sim/       the simulation's model of space: reference frames (a tree of frames, each
                  moving and turning in its parent; conversions through their nearest
                  common ancestor; plato.ReferenceFrame entities, moved each tick) and
                  integrators (semi-implicit Euler, leapfrog, Yoshida4, RK4, adaptive
                  Dormand-Prince, chosen by a plato.IntegratorDef), N-body gravity
                  (plato.GravitySystem entities whose children pull and are pulled; a
                  Barnes-Hut tree for thousands of them; star clusters to start from) and
                  diagnostics (plato.GravityProbe: energy and momentum drift, CSV)
engine/astro/     the real sky: UTC and TDB time scales, JPL's ephemeris through CSPICE,
                  worlds that start on a date (plato.Epoch, plato.InitialEphemeris)
engine/ecs/       entities and components (EnTT): transforms with parent-child hierarchy,
                  system phases (Input, Sim, PostSim, Extract, Render) and their schedule,
                  which runs non-conflicting systems in parallel by declared access,
                  typed event queues, per-system command buffers for structural changes,
                  world files and prefabs (spawn, save, load)
engine/geometry/  meshes as CPU data: box, UV sphere, icosphere, cylinder, noise-displaced
                  asteroids, flat or smooth shading; plato.Shape definitions generate them;
                  optimising, simplifying, levels of detail and meshlets (meshoptimizer);
                  joints and animation clips; the cooked .pmesh file; octrees of voxels
engine/texture/   textures: plato.Texture definitions, and cooked .ktx2 files made ready for the
                  GPU (Basis Universal)
engine/cook/      asset import and cooking: glTF files (fastgltf) into meshes, cook keys,
                  plato.ImportedMesh definitions cooked into .pmesh files, and plato.Texture
                  ones into .ktx2 files
engine/voxel/     voxel bodies: palette-compressed 32^3 chunks in a hash map, edits and ray
                  casts, greedy meshing and octrees on worker threads, FastNoise2
                  generation from plato.VoxelBody definitions
engine/terrain/   planets' ground: plato.Terrain definitions (noise, ridges, craters, a
                  heightmap, colours by height), a cube-sphere's patches made on worker
                  threads, and the quadtree that chooses which to draw, without cracks;
                  the same patches as meshes to collide with
engine/rhi/       thin Vulkan layer: device, GPU choice, validation, swapchain, debug names,
                  GPU timeline, deferred deletion, shader modules with SPIR-V reflection,
                  graphics and compute pipelines whose layouts come from reflection, buffers
                  and images (VMA), many pieces in a few buffers, a table of all textures,
                  staging uploads
engine/render/    renderer: frames in flight, swapchain rebuilds, shader library (hot reload),
                  meshes, materials (unlit, lambert, Blinn-Phong, PBR; a pipeline per
                  kind) with textures, levels of detail and joints (ADR 0044), of which the GPU
                  draws only what is seen (ADR 0042), reverse-Z depth,
                  camera and free-fly controller, procedural sky that lights the scene, HDR with
                  exposure, tone curves and bloom (ADR 0041), planet terrain, air, rings,
                  eclipses, nebulae and plumes (ADR 0043), traced shadows and
                  reflections, voxels as octrees (ADR 0045), debug drawing (lines, arrows,
                  spheres, grids, trails), GPU pass timings, overlay pass; a frame is a render graph, whose passes say what they use and get
                  their barriers from that (ADR 0040)
engine/particles/ particle clouds of 10^5 to 10^6 (rings, galaxies: plato.ParticleSystem), moved
                  by Vulkan compute and drawn from the same buffers
engine/ui/        Dear ImGui on the platform layer and renderer: debug UI, stats panels,
                  the inspector (widgets generated from reflection)
engine/render/shaders/  Slang shaders (compiled at build time; lib/ holds shared modules)
apps/sandbox/  interactive test-bed (the scene's components and systems in scene.cpp):
               `sandbox`, `sandbox --headless [--realtime]`,
               `--ticks N` / `--frames N` stop after N ticks / frames,
               `--gpu N|NAME|integrated`, `--[no-]validation`, `--no-sync-validation`,
               `--no-vsync`, `--frames-in-flight N`, `--resize-stress`, `--voxel-stress`,
               `--screenshot FILE`, `--no-hot-reload`, `--cooked-only`,
               `--no-ui`, `--world FILE` (start from a save), `--save-world FILE`,
               `--scenario FILE` (start from a scenario's world; it may have no ship),
               `--no-parallel` (every system on the main thread), `--threads N`,
               `--inspector` (open the inspector on the ship),
               `--camera-frame NAME` (start the camera in a reference frame),
               `--over LAT,LON,ALT[,HEADING[,PITCH]]` (start above a planet's ground),
               `--eye X,Y,Z,TOX,TOY,TOZ` (start at a place in the camera's frame),
               `--date UTC|now` (start a scenario of the real sky on this date),
               `--tour [NAME]`, `--tour-from S` (fly the camera along a tour),
               `--tour-record DIR,COUNT,STEP[,TICKS]` (save frames a step apart),
               `--near M` (nothing nearer is drawn), `--no-debug-draw`,
               `--no-bloom` (for comparing pictures by the pixel), `--no-culling`,
               `--no-lods` (every mesh in full detail),
               `--rays shadows|reflections|all`, `--voxels meshes|octrees`,
               `--no-ray-query` (as if the GPU could not trace rays), `--switch-stress`,
               `--no-effects` (without air, rings, nebulae, plumes and eclipses),
               `--show-levels` (tint each level of its detail),
               `--pilot NAME` (fly a craft, followed);
               F5 / F9 quick-save and quick-load
assets/        source assets, copied to <build>/bin/assets; with hot reload, apps read and
               watch this folder itself. sandbox/scene.world.json is the sandbox's scene
               (with prefabs in sandbox/prefabs/), sandbox/ship.def.json the ship's mass,
               thrust and boost, sandbox/meshes/*.shape.json its meshes (asteroids and
               all), sandbox/materials/*.material.json their materials,
               sandbox/voxels/*.voxels.json the voxel asteroid,
               sandbox/tours/*.tour.json the camera's tours,
               sandbox/models/ the station (station.glb, from tools/models/make_station.py,
               and its station.mesh.json) and explorer/, the high-resolution ship with its
               textures (tools/models/make_explorer.py); the scene's reference frames are the far moon,
               its turning surface with an outpost, a station a light-year out, and the
               orbit lab (its integrators in sandbox/integrators/*.integrator.json) and
               a star cluster,
               sandbox/environment.env.json the sun, shadows, sky and film; edit any of them while
               the sandbox runs
apps/cook/      plato-cook: cooks every imported mesh and texture that needs it (run by the build)
apps/simrun/   simrun: runs a scenario without a window and writes what it records as CSV
               (scenarios in assets/scenarios/, the bodies they use in assets/bodies/)
tools/         scripts that make source assets and test scenes, and check their pictures
tests/         unit tests (doctest); tests/shaders/ holds shaders the tests reflect
docs/          architecture, roadmap, decisions
```
