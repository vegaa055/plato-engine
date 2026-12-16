# 0014: Materials

- **Status:** accepted
- **Date:** 2026-12-16
- **Amends:** 0005 (per-instance data leaves the push constants)

## Context

Phase 3.2 gives surfaces a look of their own. Until now every mesh was lit the same way
by one hard-coded shader: vertex colour times tint, a sun, a fill and ambient light. The
roadmap asks for a `MaterialDef` asset, lambert and Blinn-Phong shading up to a simple
PBR, and pipelines per material. The 128 bytes of push constants (ADR 0005) were full,
and a material needs its parameters, and specular shading needs where the surface is
relative to the camera.

## Decisions

1. **Materials are definitions (`plato.Material@1`, `render::MaterialDef`).** A shading
   model (`unlit`, `lambert`, `blinn_phong`, `pbr`), a base colour, roughness, metallic,
   specular, shininess, emissive, `double_sided` and `blend` (`opaque` or `additive`).
   `validate()` bounds every value, so a bad file fails to load with a reason and the
   previous version stays. The colour of a surface is base colour x vertex colour x the
   instance's tint, so generated meshes keep their per-face colours and instances their
   tints.

2. **The renderer owns materials; instances name them by handle.**
   `create_material(def, name)`, `update_material` (hot reload: in place, the next frame
   draws with it), `destroy_material`. `MeshInstance::material` is a `MaterialHandle`;
   null or stale means the default material, white lambert, whose look is exactly the
   old shader's. Nothing that drew before has to change.

3. **One pipeline per (shading model, double-sided, blend).** The shading model picks the
   fragment entry point (`fs_unlit`, `fs_lambert`, `fs_blinn_phong`, `fs_pbr` in one
   `mesh.slang`); sidedness sets culling; additive blends and does not write depth.
   Pipelines are built the first time a material needs one (at most 16 combinations,
   typically a handful) and rebuilt together on shader hot reload. A pipeline that fails
   to build falls back to the default's, with an error logged. Separate entry points
   rather than one shader branching on the model: each pipeline runs only its own code,
   and the choice stays visible in RenderDoc's pipeline names.

4. **Frame data through buffer device addresses, not descriptors** (amends 0005 §3). Each
   frame slot owns one host-visible buffer, written when the slot comes round (the GPU is
   done with it): the lights, the material table, and one `GpuInstance` per draw
   (clip-from-object, the camera-relative world transform, the normal matrix, tint and
   material index). Each draw pushes 32 bytes: three device addresses and its instance's
   index. The device already enables `bufferDeviceAddress` and VMA allocates for it, so
   there are no descriptor pools, sets or layouts to manage; Slang reads the buffer
   through plain pointers. Every struct is built from 16-byte members, so C++ and Slang
   lay them out the same, and `static_assert`s pin the sizes; a test reflects the
   compiled shader and checks the push-constant size and entry points. The buffer grows
   by half again when a frame needs more. This is the storage buffer 0005 foresaw for
   Phase 3; instancing (one draw for many instances) needs only `firstInstance` now.

5. **Draws are sorted by pipeline, then mesh.** Opaque pipelines first, additive last
   (they read depth but do not write it, so they glow over what is behind them and
   through each other), then by mesh, then view order for determinism. The sandbox's 224
   draws bind 3 pipelines and each mesh once.

6. **Lighting is part of the frame.** `FrameView::lighting`: sun direction and colour, a
   fill from the opposite side, ambient. Colours are what a white lambert surface facing
   the light shows (irradiance / pi), so light values read the same across models. The
   defaults are the old shader's constants.

7. **The PBR is "lite" on purpose.** GGX distribution, height-correlated Smith
   visibility, Schlick Fresnel, a lambert diffuse reduced by what the highlight takes,
   and ambient through Karis's analytic environment BRDF (so rough and smooth surfaces
   reflect ambient differently with no environment map). Reflectance of non-metals is
   `0.16 x specular^2` (0.5: 4%). No image-based lighting, no shadows, no tone mapping
   yet: colours clamp at 1 in the sRGB swapchain. Those belong to the space look (3.5)
   and an HDR target.

## Consequences

- The sandbox's materials are files (`assets/sandbox/materials`); `sandbox.Model` gains
  a `material` name (an added field with a default, so version 2 stays).
- Per-draw cost is a 32-byte push instead of 128, plus 192 bytes written to the frame
  buffer: about 43 KB a frame for the sandbox.
- Materials are uploaded whole every frame (64 bytes each). At thousands of materials a
  persistent table with dirty updates would be better; not needed yet.
- Textures are not part of materials yet; the pointer-based frame buffer leaves room for
  bindless texture indices (the device enables descriptor indexing) when they come.
