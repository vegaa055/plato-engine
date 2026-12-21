# 0029: Collision

- **Status:** accepted
- **Date:** 2026-12-21

## Context

Phase 5.4 asks for:
- Collisions between ships and asteroids.
- Voxel chunk colliders, rebuilt when the voxels are edited.
- Contact events, which damage and debris systems act on.

Voxel bodies (ADR 0016) are volumes of 32³ chunks, which the sandbox owns, meshes and lets
the mouse carve. Physics (ADR 0026) knows only the shapes a `plato.ColliderDef` lists.
Jolt reports contacts from its worker threads, in no fixed order.

## Decisions

1. **A voxel body is a rigid body with a `plato.VoxelCollider`.**
   - **It is a shared pointer to the voxel volume.** Whoever makes the voxels hands it over
     (in the sandbox, generation does), and replacing the pointer builds the shape again.
     It is not saved: the voxels are not (ADR 0016).
   - **Its `plato.RigidBody` still says how it moves and what it is made of** (density,
     friction). Its definition need not name a collider.
   - **Physics now depends on `voxel`.**
   - **Why a pointer, not a copy:** a volume can hold megabytes. Physics reads it once a
     tick, on the thread that edits it, and mostly just to see whether it has changed.
   - **Why not a collider asset:** voxels are generated and carved while the program runs.
     They are not data on disk.

2. **Its shape has one part per chunk, made of boxes.**
   - **The shape:** a Jolt `MutableCompoundShape` with a part for each chunk that has solid
     voxels.
   - **Each part:** the chunk's solid voxels merged greedily into boxes
     (`voxel::solid_boxes`). Runs along x, then rows along y, then layers along z. Every
     solid voxel is in exactly one box. A chunk of one solid type is a single box.
   - **The transform's scale is baked into the boxes.** They are aligned with the body's
     axes, so any scale, even an uneven one, stays exact.
   - **Why not a mesh shape from the greedy mesh:**
     - Jolt's meshes are only shells: they cannot be dynamic, and fast bodies tunnel
       through them.
     - Meshing waits on worker threads, and draws T-junctions.
   - **Why not a box per voxel:** the sandbox's asteroid would be 140,000 boxes.
   - **Measured, in Release:**

     | | |
     |---|---|
     | Size | 32 chunks; 140,109 solid voxels |
     | Boxes | 6,571 (21 times fewer) |
     | Build | 7.2 ms |
     | A brush-sized carve, rebuilt | 2.2 ms |

3. **Edits rebuild only the chunks they touched.**
   - **`VoxelVolume::revision()` changes with every edit,** and when chunks are removed
     (`prune`, `clear`). Each tick, physics compares it with the revision it last built
     from. Only if it differs does it look at the chunks, each of which has a revision of
     its own.
   - **A stale chunk's part is removed, and added again** if the chunk still holds voxels.
     Jolt is then told the shape changed.
   - **Bodies within the stale chunks' bounds are woken,** so a crate asleep on carved-away
     rock falls.
   - **A dynamic voxel body weighs its voxels,** each box at the definition's density.
     - Carving one moves its centre of mass, and changes its mass and inertia. The body
       itself stays where it is.
     - Its definition must leave `mass` at 0.
     - A voxel body is never a craft.
   - **A voxel body with no solid voxel is not simulated.** Its shape is not built again
     until the volume's revision changes.

4. **Impacts are reported when two bodies begin to touch.**
   - **What a contact records:** each new contact Jolt reports (`OnContactAdded`) is
     measured and kept, under a lock:
     - the middle of its contact points;
     - its normal;
     - how fast the two were closing along that normal, at that point;
     - the energy of that closing, ½ v² / k, where k = Σ (1/m + (r × n) · I⁻¹ (r × n))
       over the dynamic bodies of the pair.

     The energy is what a perfectly inelastic impact would turn into heat, dents and
     debris. For a body against an unmoving one it is ½ m v². For two equal bodies head on
     it is ½ (m/2) v².
   - **What is sent:** after each space steps, one impact per pair (its hardest), in
     entity order. Ties are broken by place, so the threads' order does not matter.
     - Sent as `plato::physics::Impact` events (Tick cadence).
     - The same list is in `PhysicsWorld::impacts()`.
     - Bodies carry their entity in Jolt's user data.
   - **Why energy, not impulse:**
     - Jolt does not report the impulses it solves to the listener. The closing speed and
       the masses are known before it solves.
     - Energy is what breaking things takes.
   - **Why only when they begin to touch:** bodies resting together would flood the queue.
     Wear from grinding is left for later.

5. **Damage and debris are the sandbox's, not the engine's.**
   - **Why:** what an impact does to a ship is a game's design.
   - **`plato.VoxelType` gains `strength`** (J/m³), because it is a property of the
     material.
   - **The sandbox's "Impacts" system (PostSim):**
     - **Craters:** an impact on a voxel body breaks loose E / strength cubic metres, by the
       type struck, as a sphere sunk half its radius into the surface. Less than one voxel's
       worth breaks nothing.
     - **Debris:** up to 8 boxes 0.3 m across, of the struck voxel's colour, thrown out of
       the crater. They last 10 to 14 s, and break nothing themselves, so a crater does not
       set off another.
     - **Hulls:** a `sandbox.Hull` loses E / strength of its integrity. At 0 it is broken,
       and a craft's controls are removed.

6. **Voxels are generated whether or not anything is drawn.**
   - Generation moved from "Voxel bodies" (Extract, drawing only) to its own "Voxel
     generation" system (Input).
   - Why: physics needs the voxels in a headless run too.

## Consequences

- **Tests** (`tests/voxel/test_boxes.cpp`, `tests/physics/test_collision.cpp`):
  - **Boxes:**
    - Random voxels are covered exactly once, and no empty voxel is covered.
    - A ball of 11,536 voxels is 257 boxes.
  - **A voxel floor, stretched 4 times in height by its scale:** a crate stops on its top
    at 2 m, to within 1%. It reports one impact at exactly 2.0 m/s and 2000 J (½ m v² for
    1000 kg). Resting there reports nothing more.
  - **Carving under a crate asleep on the floor:** it wakes and falls through the hole. A
    crate elsewhere on the floor stays put to within 10⁻⁴ m.
  - **A dynamic voxel cube** weighs 16,000 kg, with its centre and inertia where a solid
    cube's are. Half carved away, it weighs 8000 kg, its centre has moved 0.5 m and its
    inertia is the half's, while the body has stayed where it was.
  - **Two equal balls head on** report one impact at 3 m/s and ½ (m/2) v².
  - **Refusals, by name:**
    - a dynamic voxel body given a mass;
    - a voxel body that is a craft;
    - an empty volume, simulated once it has voxels, and dropped again when carved empty;
    - another volume altogether is built afresh.
  - **27 crates falling onto a voxel floor:** 118 impacts, bit-identical with three worker
    threads or none.
- **In the sandbox:**
  - **New:**
    - A smaller asteroid of voxels sits in the rigid body lab, in front of the shuttle.
    - The shuttle has a hull that a 2 MJ impact would break.
    - The stats panel counts the impacts, craters and debris, and shows the shuttle's
      hull.
  - **Changed:**
    - The carvable asteroid is solid now.
    - The mouse's carving and building rebuild its collider as they go.
  - **A test crash at 15 m/s:** a glancing 913 kJ at 14 m/s. It carved a crater 2.6 m
    across in the regolith (227 voxels), threw 8 pieces of debris, and left the hull at
    54%.
- **Known limits:**
  - Jolt reports a contact once bodies are within its speculative distance (2 cm), so a
    near miss that close counts as an impact.
  - Bodies with "discrete" quality can pass through a wall one voxel thick at speed.
    "continuous" quality stops that.
  - Boxes meet at seams, where a body sliding across can catch. Greedy merging makes the
    seams fewer, not none.
  - A crater takes the strength of the voxel struck for the whole of its sphere.
  - The bodies bounce as though the rock held: carving takes no energy from them.
  - A dynamic voxel body carved in two stays one body.
  - Jolt keeps a shape's positions in single precision, in the body's axes: a voxel body
    tens of kilometres across loses millimetres.
- **Left for later:**
  - Splitting a carved body into separate bodies.
  - Wear from grinding contacts.
  - Colliders for only the chunks something is near, for very large volumes.
