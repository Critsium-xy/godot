# Atmosphere, VolumetricCloud & LocalVolume3D

## 1. `AtmosphereSkyMaterial` (Hillaire 3-LUT Physical Sky)

Built-in physically-based atmospheric scattering sky (`Resource`, assignable directly to `Sky.sky_material`).
- Uses 3 precomputed LUTs (transmittance, multi-scattering, sky-view LUT) in `AtmosphereRD`.
- Supports altitude-aware transmittance, dual sun/moon alignment with scene `DirectionalLight3D`s, and automatic integration with `VolumetricCloud` and `SkyRD` radiance octmap reflections.
- Query live properties via `godot_docs` for `AtmosphereSkyMaterial` when tuning Rayleigh/Mie/Ozone/altitude parameters.

---

## 2. `VolumetricCloud` Resource (Sky-Layer Clouds)

Assigned to `Environment.volumetric_cloud` (`Resource` class `VolumetricCloud`).
- **Two Render Modes** (`VolumetricCloud.RenderMode`):
  - `RENDER_MODE_VOLUMETRIC` (default): Real-time 3D raymarched cloud layer with temporal reprojection + spatial denoise, distance-adaptive steps, and depth-aware compositing with `VolumetricFog` and transparent objects.
  - `RENDER_MODE_SKY_BAKED`: Amortized baking into sky texture (`sky_baked_resolution = 768`, `sky_baked_update_frames = 64`) for low-cost sky clouds.
- **Key Features & Properties**:
  - Layer & shape: `enabled`, `coverage`, `density`, `sharpness`, `cloud_floor` (`1500m`), `cloud_ceiling` (`7500m`), `cloud_scale`, `detail_erosion`, `curl_strength`, `cloud_type_*`.
  - World-space weather mask: `weather_map` (`Texture2D`), `weather_map_as_mask` (`bool`), `weather_map_world_size` (`32000m`), plus optional `height_profile_1/2`, `shape_noise`, `detail_noise` overrides.
  - Lighting: dual Sun/Moon support, `light_absorption`, `powder_strength`, `anisotropy`, `back_anisotropy`, `multi_scatter_octaves`, `silver_lining_intensity`, `aerial_perspective_distance`.
  - Wind: `wind_direction`, `wind_speed`, `detail_wind_speed`.
  - **Ground Shadows & 3D Cloud-Gap God Rays**:
    - `cast_shadows` (`true`), `shadow_map_size` (`512`), `shadow_coverage_radius` (`16000m`, min `50m`), `shadow_strength` (`0.85`), `shadow_pcf_filter` (`true`).
    - `god_rays_enabled` (`bool`, default `true`; true GPU bypass — skips god-ray raymarch and skips the 2D cloud shadow map pass when `cast_shadows` is also `false`), `god_rays_intensity`, `god_rays_density`, `god_rays_max_distance`, `god_rays_threshold`, `god_rays_shadow_darkening` (integrates automatically with `VolumetricFog`).
  - **IBL / Reflection Integration**: Automatically injected into `SkyRD` radiance octmap via a decoupled 192×192 amortized reflection cache with a true master switch and **separate specular reflection vs diffuse ambient control**:
    - `sky_ibl_enabled` (`bool`, default `true`; true GPU bypass — skips the 192×192 reflection cache raymarch and all Sky octmap injection/diffuse-layer passes when `false`).
    - `sky_reflection_affect` (`0..1`, default `1.0`): cloud strength in specular sky reflections (water/glass/metals/SSR/RT Reflections).
    - `sky_ambient_affect` (`0..1`, default `0.30`): cloud strength in diffuse sky ambient light (coarsest irradiance layer, with hue-preserving soft-knee HDR spike compression so partly-cloudy skies preserve crisp blue-sky shadows instead of washing out white).
  - **Quality & Performance**:
    - `resolution_scale` (`RESOLUTION_HALF`, `RESOLUTION_QUARTER`, `RESOLUTION_EIGHTH`), `checkerboard_rendering` (`bool`, default `false`; halves raymarch invocations with silhouette-aware temporal reconstruction), `max_steps`, `light_steps`, `temporal_blend`, `spatial_denoise_strength` (runs at render resolution; skipped when `0`).

---

## 3. `LocalVolume3D` Node (Placeable Ground-Level Volumes)

3D scene node (`LocalVolume3D` inheriting `Node3D`, with editor 3D Gizmo). **Works standalone** — does NOT require `WorldEnvironment` or `VolumetricCloud` to render!

### Presets & Custom Shaders
- **`Preset`**: `PRESET_CUSTOM`, `PRESET_CLOUD`, `PRESET_SMOKE`, `PRESET_FIRE_SMOKE`, `PRESET_TOXIC_MIST`, `PRESET_STEAM`.
- **`Shape`**: `SHAPE_BOX`, `SHAPE_ELLIPSOID`, `SHAPE_CYLINDER`; **`BlendMode`**: `BLEND_ADD`, `BLEND_SUBTRACT`.
- **Custom Material Support**: Assign a `FogMaterial` or custom `ShaderMaterial` (`shader_type fog`) to `material`! Nekodot voxelizes it in local object space at `bake_resolution` (default `64`), including live `TIME` animation redraws.

### Per-Node Properties
- Geometry & noise: `size` (`Vector3(40, 15, 40)`), `edge_fade`, `density`, `coverage`, `noise_scale`, `detail_erosion`, `wind_direction`, `wind_speed`.
- Optical & emission: `albedo_color`, `absorption`, `anisotropy`, `emission_color`, `emission_energy`, `emission_threshold`.
- Shadows: `cast_shadow` (`true`), `receive_shadow` (`true`), `shadow_strength` (`0.85`), `shadow_softness` (`0.45`).
  - Receives illumination & shadows from `DirectionalLight3D` (PSSM or HWRT rayQuery incl. colored translucent shadows), `OmniLight3D`, `SpotLight3D`, and `AreaLight3D`.
  - Casts 3D height-sliced volumetric shadows onto Forward+ surfaces and `VolumetricFog`.

### Global `LocalVolume3D` `ProjectSettings`
- `rendering/environment/local_volume/shadow_map_size` (`64 / 128 / 256 / 512`, default `256`)
- `rendering/environment/local_volume/shadow_slices` (`8 / 16 / 32`, default `16`)
- `rendering/environment/local_volume/shadow_max_distance` (`50..10000m`, default `500.0`)
- `rendering/environment/local_volume/receive_shadows` (`true`)
- `rendering/environment/local_volume/resolution_scale` (`0 = Half`, `1 = Quarter`)
