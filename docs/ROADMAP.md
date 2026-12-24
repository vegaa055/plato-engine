# Plato Engine — Roadmap

Ten phases, each split into sub-phases. Every sub-phase ends in something you can **run or test**.
Every phase ends in a **milestone demo** that proves the pieces work together. The rules the code
follows are in [ARCHITECTURE.md](ARCHITECTURE.md).

Guiding order: **foundation → first pixels → data spine → simple worlds → Newtonian core →
rigid bodies → scale → fidelity → more physics → tools and gameplay.** Physics shows up early
(Phase 4) because it is the heart of the engine. High-fidelity rendering waits until the simulation
is solid.

```
P0 Foundations ─► P1 First Light ─► P2 Engine Spine ─┬─► P3 Simple Worlds ──────────┐
                                                     └─► P4 Newtonian Core ─► P5 Rigid Bodies ─► P6 Scale ─► P7 Fidelity
                                                                                     └─► P8 More Physics
                                                                    P9 Tools & Gameplay (grows alongside P5+)
```

P3 and P4 are independent of each other. Alternate between them when you want a change of pace.

---

## Phase 0 — Foundations

*Goal: a project that builds cleanly everywhere, with a core library and a main loop.*

| # | Sub-phase | Deliverables |
|---|---|---|
| 0.1 ✅ | Repo and build | `git init`, CMake presets (Debug/Release/RelWithDebInfo), vcpkg manifest, warnings as errors, clang-format, clang-tidy, CI (GitHub Actions: Windows and Linux) |
| 0.2 ✅ | Core library | Logging, asserts, `Result<T>` / `std::expected`, GLM aliases (`vec3`/`dvec3`), SI unit literals, GUID/`AssetId` hashing, file I/O |
| 0.3 ✅ | Memory and containers | Frame arena, pool allocator, generational `Handle<T>` + slot map, ring buffer, triple buffer, all with unit tests |
| 0.4 ✅ | Platform (SDL3) | Window, event pump, keyboard/mouse/gamepad mapped to **actions** (not raw keys), high-resolution timer |
| 0.5 ✅ | Main loop | Fixed-step simulation tick plus variable render tick (accumulator, interpolation α), `--headless` flag |

**Milestone 0:** an SDL3 window opens, input actions are logged, the fixed-step loop runs both
windowed and headless, and CI is green.

---

## Phase 1 — First Light (Vulkan bring-up)

*Goal: a correct, validation-clean Vulkan renderer skeleton.*

| # | Sub-phase | Deliverables |
|---|---|---|
| 1.1 ✅ | Device | volk + vk-bootstrap + VMA, Vulkan 1.3 (dynamic rendering, synchronization2), validation layers, debug object names. Clear the screen |
| 1.2 ✅ | Frame architecture | N frames in flight, per-frame command pools, deferred-deletion queue, swapchain recreation on resize/minimize |
| 1.3 ✅ | Shader pipeline | Slang → SPIR-V at build time, SPIRV-Reflect for layouts, shader hot reload. Procedural starfield background |
| 1.4 ✅ | Geometry | Triangle → vertex/index buffers (staging uploads) → depth buffer (**reverse-Z, infinite far**) → free-fly camera. Sky at infinity, spinning cube |
| 1.5 ✅ | Debug tooling | Dear ImGui overlay (frame time, GPU memory), Tracy zones, RenderDoc labels. GPU timestamps per pass |

**Milestone 1 ✅:** a spinning cube with a free-fly camera, an ImGui stats panel, and zero
validation errors through a resize stress test.

---

## Phase 2 — Engine Spine (ECS, reflection, assets)

*Goal: everything after this point is data-driven. This is where the data/behavior split becomes real.*

| # | Sub-phase | Deliverables |
|---|---|---|
| 2.1 ✅ | ECS | EnTT integration, `Transform` (all double: see ADR 0007), hierarchy, system phases (`Input → Sim → PostSim → Extract → Render`) |
| 2.2 ✅ | Reflection | Type registry, glaze JSON read/write, binary format, `$type@version` + migration hooks (ADR 0008) |
| 2.3 ✅ | Asset system | `AssetId`, registry, `AssetHandle<T>`, async load (own worker threads until the 2.5 job system), ref counting, **hot reload** of `*.def.json` (ADR 0009) |
| 2.4 ✅ | Worlds and prefabs | Save/load a whole world; spawn entities from definition "archetypes" (prefabs); deferred command buffer for structural changes (ADR 0010) |
| 2.5 ✅ | Events and jobs | Typed event queues (frame and tick cadences, a cursor per reader), enkiTS job system in `core`, parallel stages of systems by declared access, asset loads as jobs (ADR 0011) |
| 2.6 ✅ | Inspector | ImGui inspector **generated from reflection**: edit any component or definition live; apply and save definitions; save the world over its scene file (ADR 0012) |

**Milestone 2:** a scene defined entirely in JSON loads, is edited in the auto-generated
inspector, saves, reloads identically, and hot-reloads when its file changes on disk.

---

## Phase 3 — Simple Worlds (low-poly and voxels)

*Goal: build space scenes from simple, procedural geometry.*

| # | Sub-phase | Deliverables |
|---|---|---|
| 3.1 ✅ | Procedural primitives | Cube, UV/ico-sphere, cylinder, low-poly asteroid generator (noise-displaced icosphere), flat shading; shapes as `plato.Shape` assets, regenerated on reload (ADR 0013) |
| 3.2 ✅ | Materials v1 | `MaterialDef` asset, Lambert/Blinn-Phong → simple PBR-lite, per-material pipelines; frame data through buffer device addresses (ADR 0014) |
| 3.3 ✅ | Debug draw | Immediate-mode lines, arrows, spheres, grids, **orbit trails**, velocity/force vectors (you will use these constantly); camera-relative from doubles, depth-tested or over everything (ADR 0015) |
| 3.4 ✅ | Voxels | Chunked grid (`ivec3 → 32³ chunk` hash map), palette compression, **greedy meshing** on worker threads, FastNoise2 generation, add/remove voxels; bodies as `plato.VoxelBody` assets, ray-cast carving and building (ADR 0016) |
| 3.5 ✅ | Space look v1 | Directional "sun" light, **cascaded shadow maps**, procedural starfield (point sprites), skybox (a baked nebula cube and an analytic sun disc); the look as a `plato.Environment` asset (ADR 0017) |
| 3.6 ✅ | Asset import | fastgltf import + meshoptimizer, offline **cooker** (`source → .pmesh` binary); imported meshes as `plato.ImportedMesh` assets, cooked at build time and when stale, swapped in when their sources change (ADR 0018) |

**Milestone 3:** a low-poly asteroid field around a carvable voxel asteroid, lit by a sun,
against a starfield.

---

## Phase 4 — Newtonian Core (Physics I: celestial mechanics)

*Goal: an accurate, validated, headless-capable gravity simulation. The heart of the engine.*

| # | Sub-phase | Deliverables |
|---|---|---|
| 4.1 ✅ | Units and frames | SI everywhere, reference-frame tree (barycentric → body-inertial → body-fixed rotating), **floating origin / camera-relative rendering**; frames as `plato.ReferenceFrame` entities, the camera drawn from its own frame and moving between frames as it flies (ADR 0019) |
| 4.2 ✅ | Integrator library | Semi-implicit Euler, velocity Verlet/leapfrog, Yoshida 4th-order (symplectic), RK4, Dormand–Prince RK45 (adaptive). Selected through an `IntegratorDef`; checked against known answers (orders, 1,000 periods, bounded energy, the figure-8); the sandbox's orbit lab flies all five side by side (ADR 0020) |
| 4.3 ✅ | Direct N-body | O(N²) gravity with Plummer softening, SoA layout, SSE2 kernel (bit-identical to scalar) split across jobs. `GravitySystem` / `GravitySource` / `GravityAffected` components; the sandbox's 512-star cluster (ADR 0021) |
| 4.4 ✅ | Diagnostics | Probes for total energy, linear and angular momentum (`plato.GravityProbe`); ImPlot live graphs (F4), the orbit lab's integrators compared; CSV export, headless too (`--probe-csv`) (ADR 0022) |
| 4.5 ✅ | Orbital toolkit | State vector ↔ Keplerian elements, Kepler's-equation solver, conics of every kind (`sim::Conic`); bodies **on rails** (`plato.Orbit`), craft coasting on patched conics between spheres of influence (`plato.Coast`), Lagrange points; the path drawn is the path flown (ADR 0023) |
| 4.6 ✅ | Time control | Pause, single-step; time warp by longer ticks, never larger steps (`FixedStepClock`); gravity switches integrator by the tick's length (`warp_integrator`); what cannot keep up holds the warp back and is named (`sim::WarpLimit`); world files hold their time (ADR 0024) |
| 4.7 ✅ | `simrun` CLI | Headless runner: `simrun scenario.json --out run.csv`. Same scenario files as the sandbox (`--scenario`); bodies as prefabs, starting orbits as elements of centres of mass (`plato.InitialOrbit`), state hashes; the Sun–Earth–Moon year checked against the sky (ADR 0025) |

**Physics truth tests (in CI):**
- A two-body circular orbit returns to its start within tolerance after 1,000 periods (symplectic integrators).
- Energy drift stays bounded and does not grow secularly for leapfrog and Yoshida4.
- The figure-8 three-body orbit (Chenciner–Montgomery) holds its shape for several periods.
- Elements → state → elements round-trips to 1e-12 relative error.
- A body at the Sun–Earth L4 point stays nearby.
- Determinism: the same scenario run twice produces bit-identical snapshot hashes.

**Milestone 4:** a Sun–Earth–Moon (then full planetary) scenario at variable time warp, with orbit
lines and a live energy-drift graph, that also runs headless from `simrun`.

---

## Phase 5 — Rigid Bodies (Physics II: Jolt integration)

*Goal: things you can touch, such as ships, debris and asteroids, living inside the gravity field.*

| # | Sub-phase | Deliverables |
|---|---|---|
| 5.1 ✅ | Jolt bridge | Jolt built with `JPH_DOUBLE_PRECISION` (and cross-platform determinism), `RigidBodyDef` / `ColliderDef` assets, component ↔ Jolt body sync, Jolt using the engine job system; one Jolt space per reference frame; what cannot be simulated is named (ADR 0026) |
| 5.2 ✅ | Gravity coupling | Jolt gravity set to zero; per-body forces from the `sim` gravity field; tidal approximation inside local "physics bubbles": each space falls freely with its frame, feels its own sources in full and the rest as tides, and a turning frame's centrifugal and Coriolis terms (ADR 0027) |
| 5.3 ✅ | Spacecraft dynamics | `ThrusterDef`, RCS, mass properties that change with fuel (Tsiolkovsky), reaction wheels, 6DOF flight assist (PID controllers as data); thrusters throttled by least squares with torque first, wheels whose momentum turns with the craft (ADR 0028) |
| 5.4 ✅ | Collision | Ship ↔ asteroid, voxel chunk colliders (rebuilt on edit), contact events → damage/debris systems; chunks as greedily merged boxes, impacts with their closing speed and energy, craters by the voxels' strength (ADR 0029) |
| 5.5 ✅ | On-rails ↔ off-rails | Distant bodies propagate analytically and are promoted to full simulation near the action, then demoted again without losing their state; rail switches about foci, handed over at the end of a tick (ADR 0030) |
| 5.6 ✅ | Constraints | Docking (fixed and hinge constraints), tethers, multi-part ships; joints as entities naming bodies by key, a recorded pose, breaking that carries only its strength, docking ports (ADR 0031) |

**Milestone 5 ✅:** fly a Newtonian ship around a voxel asteroid that is itself in orbit, collide
with it, dig into it, and dock with a station. Bodies cross from frame to frame, so the shuttle
flies from the station to the orbiting moonlet (ADR 0032).

---

## Phase 6 — Scale (big simulations)

*Goal: from a cockpit to a galaxy in one continuous zoom.*

| # | Sub-phase | Deliverables |
|---|---|---|
| 6.1 ✅ | Barnes–Hut | Octree gravity, O(N log N), with θ tunable in the scenario; accuracy compared against direct sum; quadrupole cells, star clusters made on loading (ADR 0033) |
| 6.2 ✅ | GPU N-body | Vulkan compute for 10⁵–10⁶ particles (rings, debris disks, galaxy collisions), rendered straight from GPU buffers; particles that pull and tracers that do not, on steps of their own (ADR 0034) |
| 6.3 ✅ | Planet LOD | Cube-sphere quadtree terrain, noise or heightmap elevation, cracks fixed between LOD levels; from orbit to standing on it, on whole-number vertices, blending from level to level (ADR 0035) |
| 6.4 ✅ | Extreme depth range | Precision test scene (1 mm to 1 AU); it showed that reverse-Z needs neither logarithmic depth nor several frusta, only a nearer near plane (0.1 mm) and mesh vertices that do not jitter beside large meshes (ADR 0036) |
| 6.5 ✅ | Real data | The Sun, Moon and planets on any date from 1849 to 2150, from JPL's DE440 through CSPICE; TDB/UTC time scales; the 8,920 naked-eye stars of the HYG catalogue; our own gravity stays within 100 km of JPL over a year (ADR 0037) |
| 6.6 ✅ | Ground collision | Planets' ground is solid: collision patches made under each body in the tick that needs them, the same bit for bit on any number of threads; nothing falls through at up to 50 km/s; a lander that lands itself on the moon (ADR 0039) |

**Milestone 6 ✅:** start in a cockpit, zoom out to the real solar system on the correct date, then
switch to a 100k-particle galaxy collision, with no visible jitter at any scale. `sandbox --tour`
flies it: from buttons a few millimetres wide to 4,000 AU, then 136,000 particles; the largest
wobble measured in its pictures is a thousandth of a pixel (ADR 0038).

---

## Phase 7 — Fidelity (high-resolution rendering)

*Goal: high-resolution models and modern rendering, now that the simulation underneath is solid.*

| # | Sub-phase | Deliverables |
|---|---|---|
| 7.1 ✅ | Render graph | Passes say which images and buffers they use; the barriers between them, which of them run, and the images made only for them (which share memory) follow from that. The picture is the same in every pixel (ADR 0040) |
| 7.2 ✅ | PBR | The scene is drawn as light, in 16-bit floats, and made into a picture by bloom, exposure (fixed or automatic) and a tone curve; the sky lights things and is reflected in them by roughness; metallic-roughness materials give back all the light they get, to within 1% (ADR 0041) |
| 7.3 ✅ | GPU-driven | Meshes are pieces of a few large buffers that shaders reach by address, split into meshlets; compute shaders leave out those that are outside the view, facing away or hidden (by a depth pyramid, in two passes) and write the indirect draws of the rest, for the camera and for the shadows. The picture is the same in every pixel (ADR 0042). Mesh shaders were not needed; the table of textures came with the first textures (7.5) |
| 7.4 ✅ | Space effects | Atmospheric scattering, planetary rings, eclipse shadows with their penumbra, volumetric nebulae and engine plumes, all from definitions. One function says how much sunlight reaches a point, past planets, through air and through rings (ADR 0043) |
| 7.5 ✅ | High-res assets | Textures are cooked into KTX2 files (Basis Universal) and are all in one table that shaders index; the cooker makes meshlets and levels of detail, and each instance is drawn with the coarsest that is off by no more than a pixel; skinned and jointed meshes are moved by a compute shader, from clips in the glTF file (ADR 0044) |
| 7.6 ✅ | Optional | On GPUs with ray queries (`VK_KHR_ray_query`), the sun's shadows and reflections can be traced, through meshes, jointed ones and voxels; voxel bodies can be drawn from sparse octrees, made again chunk by chunk when edited, instead of as meshes. Both are off by default (ADR 0045) |

**Milestone 7:** a high-resolution PBR ship model in orbit over a planet with an atmosphere
and rings, at a stable frame rate. ✅ `sandbox --tour sandbox.tours.ship_in_orbit`: a 45 m ship
of 457,000 triangles with ten textures and a boom that moves. A frame takes 4.3 ms on average all
along the tour. From 6 and 40 m away the GPU needs 1.3 and 0.7 ms of that, and 99% of frames come
within 4.7 ms (RTX 2080 Ti, 1280 × 720).

---

## Phase 8 — More Physics (beyond point-mass gravity)

*Goal: turn the `sim` module into a general framework for coupled simulations.*

| # | Sub-phase | Deliverables |
|---|---|---|
| 8.1 | Perturbations | J2 oblateness, atmospheric drag (exponential atmosphere), solar radiation pressure, tidal forces |
| 8.2 | Accuracy tier | Optional 1st-order post-Newtonian correction (reproduce Mercury's perihelion precession) |
| 8.3 | Particles and fluids | SPH for gas clouds and exhaust plumes; charged particles under Lorentz force; simple magnetospheres |
| 8.4 | Ship systems | Power, heat, life support, damage as data-driven graphs (`SystemGraphDef`) |
| 8.5 | Sim framework | Pluggable `Model` modules with declared inputs and outputs, multi-rate stepping, coupling between models |

**Milestone 8:** a scenario that couples orbital mechanics, drag-driven orbital decay, and a ship's
thermal/power model, defined entirely in data and validated in `simrun`.

---

## Phase 9 — Tools and Gameplay

*Grows alongside Phases 5 onward; start pieces as soon as you feel the friction.*

| # | Sub-phase | Deliverables |
|---|---|---|
| 9.1 | Editor | Docking ImGui editor: hierarchy, inspector, asset browser, ImGuizmo, **undo/redo** as commands applied to data |
| 9.2 | Scripting | Lua + sol2; scripts read and write components only, with no hidden state |
| 9.3 | Audio | miniaudio; sound only in pressurized spaces or through the hull 🙂 |
| 9.4 | Game UI | RmlUi HUDs, menus, flight instruments |
| 9.5 | Persistence | Save games are world snapshots plus a definition-version manifest |
| 9.6 | Distribution | Asset packing, data-only mod packs, release builds |
| 9.7 | Optional: networking | Deterministic lockstep for sims, or client-server for games |

**Milestone 9:** a small playable sci-fi vertical slice built almost entirely in data and scripts,
with no engine changes needed.

---

## Working habits

- **One sub-phase per branch/PR.** Keep `main` always buildable.
- **Every sub-phase adds tests or a sandbox scene** that would catch it breaking.
- **Keep a `docs/decisions/` folder** of short architecture decision records (ADRs) for choices you
  might later question (EnTT vs flecs, Slang vs GLSL, Z-up vs Y-up).
- **Profile before optimizing.** Tracy zones go in from Phase 1, so you always know where the time goes.
- **Simulation scenarios double as regression tests:** run them in CI with `simrun` and compare
  snapshot hashes and conservation errors against stored baselines.
