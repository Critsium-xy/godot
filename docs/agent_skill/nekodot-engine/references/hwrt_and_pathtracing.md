# HWRT, Path Tracing, Bindless & NVIDIA Streamline (DLSS)

## 1. Hardware Raytracing (HWRT)

Requires Vulkan `VK_KHR_ray_query`, `bufferDeviceAddress`, and descriptor indexing (`SUPPORTS_BINDLESS_TEXTURES`). Uses a **unified `UPDATE_AFTER_BIND` bindless texture table** (`BindlessBlock`, shared with Path Tracing; initial capacity 16,384, up to 128,000, zero descriptor-set rebuilds on texture churn).

### Global & Scene Settings (`ProjectSettings`)
| Key | Default | Notes |
| --- | --- | --- |
| `rendering/raytracing/enabled` | `true` | Master HWRT switch |
| `rendering/raytracing/denoiser` | `0` | `0 = Built-in (SVGF)`, `1 = DLSS Ray Reconstruction` |
| `rendering/raytracing/scene/lod_simplification` | `2` | `0 = Off (LOD 0)`, `1 = Reflections & GI Only`, `2 = Reflections GI & Distant Shadows`, `3 = All RT Passes` |
| `rendering/raytracing/scene/proxy_lod_bias` | `0.5` | `0.0..1.0` |
| `rendering/raytracing/scene/shadow_lod0_distance` | `25.0` | Meters within which shadows force LOD 0 |
| `rendering/raytracing/scene/min_proxy_size` | `0.25` | Minimum proxy size in meters |
| `rendering/raytracing/scene/max_dynamic_mesh_distance` | `40.0` | Max distance for dynamic/deformed BLAS updates |
| `rendering/raytracing/scene/max_instances` | `16384` | `256..131072` |

### RT Shadows
- `rendering/raytracing/shadows/enabled` (default `true`)
- `rendering/raytracing/shadows/default_mode`: `0 = Per-Light (Opt-In)`, `1 = All Shadow Lights`
- `rendering/raytracing/shadows/colored_translucent_shadows` (`true`), `max_translucent_bounces` (`8`)
- `rendering/raytracing/shadows/soft_shadow_samples` (`1..8`, default `1`), `max_lights` (`1..8`, default `4`), `normal_bias` (`0.004`)
- `rendering/raytracing/shadows/max_multimesh_instances` (`8192`)
- `rendering/raytracing/shadows/volumetric_fog` (`true`) — traces HWRT shadows directly inside `VolumetricFog` (and `LocalVolume3D` also supports HWRT directional shadows).
- Vertex-displaced shadow casters automatically fall back / combine with raster shadow maps so animated foliage/grass still casts accurate shadows.

### RT Reflections
- `rendering/raytracing/reflections/enabled` (default `false`)
- `rendering/raytracing/reflections/default_mode`: `0 = Per-Object (Opt-In)`, `1 = All Opaque Surfaces`
  - Per-object override on `GeometryInstance3D`: `RAYTRACED_REFLECTION_AUTO`, `RAYTRACED_REFLECTION_ENABLED`, `RAYTRACED_REFLECTION_DISABLED`.
- `rendering/raytracing/reflections/max_roughness` (`0.75`), `max_distance` (`100.0`, range `5..5000`), `normal_bias` (`0.01`)
- `rendering/raytracing/reflections/half_resolution` (`false`), `bilateral_upsample` (`true`)
- `rendering/raytracing/reflections/raytraced_hit_shadows` (`true`), `hybrid_ssr` (`false`)

### RTAO (Raytraced Ambient Occlusion)
- `rendering/raytracing/ao/enabled` (default `false`)
- `rendering/raytracing/ao/samples_per_pixel` (`2`), `half_resolution` (`true`), `normal_bias` (`0.0008`), `falloff` (`1.0`)
- `rendering/raytracing/ao/bent_normals` (`true`), `specular_occlusion` (`true`, uses Lagarde 2014 smooth specular occlusion with roughness-gated bent-normal cone blend), `alpha_test` (`true`), `denoise_iterations` (`3`)

### RTGI (Raytraced Global Illumination)
- `rendering/raytracing/gi/enabled` (default `false`)
- `rendering/raytracing/gi/activation_mode`: `0 = Always`, `1 = Replace SDFGI` (overrides HDDAGI / VoxelGI / SSIL when active)
- `rendering/raytracing/gi/samples_per_pixel` (`1`), `half_resolution` (`true`), `max_distance` (`40.0`), `energy` (`1.0`), `normal_bias` (`0.004`)
- `rendering/raytracing/gi/raytraced_hit_shadows` (`true`)
- `rendering/raytracing/gi/multi_bounce`: `0 = Off (Single Bounce)`, `1 = Screen-Space Feedback`, `2 = SHaRC World Cache`
- `rendering/raytracing/gi/bounce_energy` (`0.85`), `sharc_cell_size` (`0.35`), `denoise_iterations` (`4`), `firefly_clamp` (`10.0`)

---

## 2. Real-Time Path Tracing

Enabled per `Environment` resource (replaces Forward+ raster lighting for non-multiview, non-reflection-probe viewports):
- `Environment.pathtracing_enabled` (`bool`)
- `Environment.pathtracing_samples_per_pixel` (`int`)
- `Environment.pathtracing_max_bounces` (`int`)
- `Environment.pathtracing_denoiser` (`RSE::PathtracingDenoiser`)
- `Environment.pathtracing_debug_mode` (`Environment::PathtracingDebugMode`)

Supports native `AreaLight3D` (spherical rect sampling + MIS), `VolumetricFog` PT shadow tracing (reusing PT TLAS + shared `BindlessBlock`), and unified static BLAS cache in `MeshStorage`.

### Path Tracing `ProjectSettings`
- `rendering/pathtracing/use_shader_execution_reordering` (`true`)
- `rendering/pathtracing/use_simple_shadows` (`false`)
- `rendering/pathtracing/async_shader_compilation` (`true`)
- `rendering/pathtracing/multimesh_cache_cpu_transforms` (`false`)
- `rendering/pathtracing/deformed_mesh_cache_ttl_frames` (`60`)
- `rendering/pathtracing/multimesh_blas_cache_ttl_frames` (`3600`)
- `rendering/pathtracing/multimesh_merged_blas_max_triangles` (`65536`)

---

## 3. NVIDIA Streamline (DLSS / DLSS-RR / Reflex)

Windows-only (built when `STREAMLINE_ENABLED`).
- **Enable DLSS Super Resolution**: `rendering/scaling_3d/mode.windows = 6` (`NVIDIA DLSS (Temporal)`), with `rendering/scaling_3d/scale` (e.g. `0.5` Performance, `0.67` Quality, `1.0` DLAA).
- **Streamline `ProjectSettings`**:
  - `rendering/streamline/dlss_preset` (`"?"`, `"F".."O"`)
  - `rendering/streamline/dlss_ray_reconstruction_preset` (`"?"`, `"D".."O"`; `"E"` recommended for RR)
  - `rendering/streamline/reflex_mode` (`0 = Off`, `1 = On`, `2 = On + Boost`)
  - `rendering/streamline/reflex_frame_limit_us` (`0` = unlimited)
  - `rendering/streamline/streamline_log` (`false`), `rendering/streamline/streamline_imgui` (`false`)
- **SVGF vs DLSS-RR trade-off**: DLSS-RR replaces separate spatial-temporal denoisers + upscaling with one neural pass (far better glossy/rough reflections, no ghosting/specular smear), at a higher fixed per-frame GPU cost (~3–5 ms at 1080p/1440p on mid-range RTX).

---

## 4. Custom Viewport Debug Draw Modes (`RenderingServer`)
- `31`: `VIEWPORT_DEBUG_DRAW_RT_SCENE`
- `32`: `VIEWPORT_DEBUG_DRAW_RT_SCENE_LOD`
- `33`: `VIEWPORT_DEBUG_DRAW_DLSS_RR_DIFFUSE_ALBEDO`
- `34`: `VIEWPORT_DEBUG_DRAW_DLSS_RR_SPECULAR_ALBEDO`
- `35`: `VIEWPORT_DEBUG_DRAW_DLSS_RR_NORMAL_ROUGHNESS`
- `36`: `VIEWPORT_DEBUG_DRAW_DLSS_RR_SPECULAR_HIT_DIST`
- `37`: `VIEWPORT_DEBUG_DRAW_RECONSTRUCTED_DEPTH`
