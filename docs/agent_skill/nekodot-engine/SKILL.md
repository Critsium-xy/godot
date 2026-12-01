---
name: nekodot-engine
description: >-
  Reference guide for the custom Nekodot engine (modified Godot 4.8 Forward+ with
  HWRT, unified UPDATE_AFTER_BIND bindless textures, Path Tracing, NVIDIA Streamline
  DLSS / DLSS-RR / Reflex, HDDAGI with Screen Probes, Hillaire AtmosphereSkyMaterial,
  VolumetricCloud, LocalVolume3D, AreaLight3D, Texture Streaming, and built-in Voxel
  / GodotSteam modules). Activate whenever working inside a Godot project targeting
  Nekodot, configuring rendering/lighting/GI/environment/clouds/raytracing/DLSS, or
  using custom engine classes or ProjectSettings.
---

# Nekodot Engine Reference

This project runs on **Nekodot**, a custom fork of **Godot 4.8 (Forward+ / Vulkan)** with major rendering and module extensions. **Do not assume vanilla Godot 4.x limitations** (e.g., no hardware raytracing, no DLSS, no volumetric clouds, no AreaLight3D, or SDFGI-only dynamic GI).

## Local Engine Paths

- **Editor binary (Windows)**: `C:\Users\Ccrit\Documents\Godot\Source\nekodot\godot\bin\nekodot\godot.windows.editor.x86_64.exe`
- **Console binary (for CLI / tests)**: `C:\Users\Ccrit\Documents\Godot\Source\nekodot\godot\bin\nekodot\godot.windows.editor.x86_64.console.exe`
- **Engine source repo**: `C:\Users\Ccrit\Documents\Godot\Source\nekodot\godot`

## How to Verify Live Engine APIs

When exact property names, enum integers, or method signatures matter:
1. Check the topic reference below first.
2. If the Nekodot editor is running with `godot-mcp`, call `godot_docs` to inspect the **live ClassDB** of the running custom build (always authoritative).
3. Never invent vanilla-Godot workarounds for features Nekodot already provides natively.

## Custom Subsystems Index

Read only the reference file(s) relevant to your task:

- **Hardware Raytracing (HWRT), Path Tracing & NVIDIA Streamline (DLSS / DLSS-RR / Reflex)**:
  [references/hwrt_and_pathtracing.md](./references/hwrt_and_pathtracing.md)
  - RT Shadows (incl. Volumetric Fog & LocalVolume3D RT shadows), RTAO, RT Reflections, RTGI (SHaRC multi-bounce), unified `UPDATE_AFTER_BIND` bindless textures, SVGF vs DLSS-RR denoiser, Path Tracing (`Environment.pathtracing_*`), `rendering/scaling_3d/mode.windows = 6` (DLSS), debug draw modes `31..37`.
- **HDDAGI (Dynamic GI), Screen Probes & Lighting/Shadow Extensions**:
  [references/hddagi_and_lighting.md](./references/hddagi_and_lighting.md)
  - HDDAGI (`Environment.dynamic_gi_*`, replaces legacy SDFGI), Screen Probes + SVGF, `GeometryInstance3D.GI_MODE_RIGID`, GI full-res under temporal upscaling, `AreaLight3D`, Contact Shadows, Multi-bounce Occlusion, OmniLight shadow atlas caching.
- **Atmosphere, Volumetric Clouds & Local Volumetric Effects**:
  [references/atmosphere_and_volumetrics.md](./references/atmosphere_and_volumetrics.md)
  - `AtmosphereSkyMaterial` (Hillaire 3-LUT), `VolumetricCloud` resource on `Environment` (Sky-Baked & Volumetric 3D, 2D cloud shadow map, 3D cloud-gap God Rays, SkyRD reflection cache), `LocalVolume3D` node (Cloud/Smoke/Fire/Toxic/Steam presets, `FogMaterial` / `shader_type fog` local voxelization, 3D height-sliced shadows, Directional/Omni/Spot/AreaLight lighting).
- **Bundled Custom Modules**:
  [references/custom_modules.md](./references/custom_modules.md)
  - `voxel` (`zylann/godot_voxel`, synced to upstream master `4b29b078`), `texture_streaming` (`rendering/textures/streaming/*`), `godotsteam` / `godotsteam_multiplayer_peer`, `objectdb_profiler`.

## Key Differences & Gotchas vs Vanilla Godot

1. **SDFGI is replaced by HDDAGI**: Use `Environment.dynamic_gi_*` properties and `rendering/global_illumination/hddagi/*` settings (legacy `sdfgi_*` names remain as compatibility aliases).
2. **RTGI automatically overrides HDDAGI/VoxelGI/SSIL** when `rendering/raytracing/gi/enabled = true` (depending on `activation_mode`: `0 = Always`, `1 = Replace SDFGI`).
3. **RT Shadows & RT Reflections default to Opt-In**: `default_mode = 0` (`Per-Light` / `Per-Object`). Set `default_mode = 1` globally or enable per `Light3D` / `GeometryInstance3D` (`RAYTRACED_REFLECTION_ENABLED`).
4. **Terrain3D & Vertex-Displaced Meshes**: HDDAGI voxelizes via GPU `vertex()` + `fragment()` (works natively with Terrain3D when `GI_MODE_STATIC` is set), whereas HWRT/Path Tracing BLASes use static vertex buffers (vertex-displaced shadow casters automatically combine with raster shadows when needed).
5. **DLSS is Windows-only via Streamline**: Set `rendering/scaling_3d/mode.windows = 6` (`NVIDIA DLSS (Temporal)`). DLSS-RR denoiser (`rendering/raytracing/denoiser = 1`) yields much cleaner glossy/rough reflections than SVGF at higher fixed neural inference cost.
