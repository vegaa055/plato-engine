# 0019: Reference frames and the camera's frame

- **Status:** accepted
- **Date:** 2026-12-18

## Context

Phase 4.1 opens the simulation phases with units and frames: SI everywhere, a
reference-frame tree (barycentric → body-inertial → body-fixed rotating), and a
floating origin with camera-relative rendering.

Camera-relative rendering was already in place (ADR 0005):
- positions are doubles;
- the renderer subtracts the camera's position before anything becomes a float;
- the view matrix holds rotation only.

That holds to about 1 AU, where a double resolves 30 µm. Beyond that it does not:
- a light-year is 9.5 × 10¹⁵ m, and double holds it only to 2 m;
- a station a light-year out, placed in one world-wide frame, jitters by metres
  however it is drawn;
- a planet's surface turns, and something standing on it should be still in the
  frame it stands in, not tracked through its spin.

The architecture already planned the answer (§5): store positions relative to the
nearest frame, never to one galactic origin.

## Decisions

1. **`sim::FrameTree`: a tree of frames, each placed relative to its parent.**
   - **What a frame holds:** a `Motion` relative to its parent, in the parent's axes:
     - the origin's position and velocity;
     - its axes' orientation;
     - their angular velocity.
     It also has an optional extent and a name.
   - **The root** is the world's frame (barycentric in N-body scenes).
   - **Kinds** come from the motion: a frame whose axes turn is rotating (body-fixed);
     one whose axes do not is inertial (body-inertial).
   - **Conversions** move positions, velocities, directions, orientations and whole
     motions between any two frames:
     - each step up applies `x_P = r + q x_F` and
       `v_P = v + ω × (q x_F) + q v_F`;
     - each step down applies the inverse;
     - angular velocities add.
   - **Precision:** conversions go through the two frames' nearest common ancestor,
     never further up. Two things in a system a light-year out are compared with
     numbers the size of that system: a millimetre stays a millimetre.
   - **No clock:** the tree is plain data, where each frame is now. Whoever moves the
     frames rebuilds it each tick.
2. **Frames in a world are entities, and the entity hierarchy is the frame tree.**
   - **The component:** `plato.ReferenceFrame@1` (`sim::ReferenceFrame`) makes its
     entity a frame origin. It holds:
     - `velocity` and `angular_velocity`, in the space the entity's Transform is in;
     - `extent`.
   - **The boundary:** `ecs` gains one tag, `ecs::FrameOrigin`. `sim` adds it with the
     component through an EnTT construct hook, and it is never saved.
     `update_world_transforms`, `compute_world_transform`, `settle` and
     `set_parent(Keep::World)` treat it as a boundary: a descendant's world transform
     is relative to its nearest frame origin, not the world's.
   - **Scale:** a frame entity's own scale stays its own, so a planet mesh scaled 2,000
     times can be its frame's entity without scaling what stands on it.
   - **`ecs::frame_of(entity)`** names the frame an entity is in.
   - **Without frames** a world behaves exactly as before.
3. **Frames move by their own motion for now.**
   - Sim "Move frames" translates each frame by its velocity and turns it by its
     angular velocity, exactly for a constant rate.
   - PostSim "Build frames", after "Update world transforms", snapshots the tree into
     the `sim::Frames` resource.
   - For drawing, `Frames::build(registry, alpha)` gives a tree interpolated between
     ticks like everything else.
   - N-body (4.3) and on-rails orbits (4.5) will move body frames instead; nothing
     that reads frames changes.
4. **The floating origin is the camera's frame.**
   - **Where the camera lives:** the sandbox keeps the camera in a frame (`camera_frame_`)
     and draws everything in it.
   - **Extract:**
     - `RenderFrame::place` puts each entity's interpolated transform in that frame;
     - `pose_of` gives a frame's pose for many points (trails, grids);
     - the voxel tool's ray and the voxel chunks go through the same helper.
   - **The renderer** still subtracts the camera's position. Both sides are near the
     camera's frame origin, so the numbers stay small wherever the frame is.
   - **Moving between frames:** as the camera flies, `FrameTree::locate` moves it into
     the smallest frame whose extent it is within, and out of one once it is past 1.1
     extents. The camera keeps its place and direction across the move, and the
     difference between entering and leaving stops a camera on the boundary from
     flickering between frames.
   - **Following the ship** puts the camera in the ship's frame.
   - **Jumping:** the stats panel jumps the camera to any frame, and `--camera-frame
     NAME` starts it in one.
   - Physics in later phases will take the same approach: each simulated region in a
     local frame.
5. **The sky is fixed to the root's axes: `FrameView::sky_orientation`.**
   - This is the rotation from the view's axes to the sky's.
   - The renderer draws the background and the stars with the camera turned by it,
     and turns the sun's disc with it.
   - Meshes, shadows and lighting stay in the view's frame: the sandbox turns the
     sun's direction into it.
   - On a turning planet's surface, the ground is still and the sky turns overhead.
6. **SI stays the rule.**
   - The new constants are the Moon's GM, the Earth's equatorial radius, its rotation
     rate and sidereal day, and the Moon's semi-major axis.
   - The new literals are `_Mm` and `_Gm`, for megametres and gigametres.
   - Tests check them against each other: one turn per sidereal day, and Kepler's
     third law giving the sidereal month.

## Consequences

- **The sandbox scene now has frames:**
  - the far moon, a body-inertial frame with a 6 km extent;
  - its surface, a body-fixed frame turning once in about ten minutes, with an
    outpost standing on it;
  - a station one light-year out, in a frame drifting at 25 km/s.
  Each draws cleanly from inside its own frame. On the surface, the outpost holds
  still to the pixel while the sky turns.
- Anything that draws in the sandbox places its positions with `RenderFrame`. An
  Extract system that forgets will draw a far frame's contents at the wrong place,
  not at a wrong precision; that is easy to see.
- `set_parent(Keep::World)` keeps positions within one frame. Moving an entity
  between frames is a conversion through `sim::Frames`.
- A frame's velocity is only exact when the frame sits directly under its enclosing
  frame, or under entities that do not move within it. That is enough until bodies
  own frames in 4.3.
