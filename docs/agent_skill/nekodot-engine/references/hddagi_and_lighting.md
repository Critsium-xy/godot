# HDDAGI (Dynamic GI) & Lighting / Shadow Extensions

## 1. HDDAGI (Hierarchical DDA Global Illumination)

HDDAGI replaces vanilla Godot's SDFGI with a hierarchical 64-tree voxel DDA GI system plus optional **Screen Probes + SVGF** and a **Rigid Dynamic Object Cache**.

### `Environment` Properties
- `dynamic_gi_enabled` (`bool`, legacy alias `sdfgi_enabled`)
- `dynamic_gi_cascades` (`int`), `dynamic_gi_min_cell_size` (`float`), `dynamic_gi_max_distance` (`float`), `dynamic_gi_cascade0_distance` (`float`)
- `dynamic_gi_cascade_format` (`DynamicGICascadeFormat`)
- `dynamic_gi_filter_probes` (`bool`), `dynamic_gi_bounce_feedback` (`float`), `dynamic_gi_read_sky_light` (`bool`), `dynamic_gi_energy` (`float`)
- `dynamic_gi_normal_bias` (`float`), `dynamic_gi_probe_bias` (`float`)
- `dynamic_gi_screen_probes_enabled` (`bool`), `dynamic_gi_screen_probe_normal_bias` (`float`)
- `dynamic_gi_camera_local_anchor_offset` (`Vector3`), `dynamic_gi_cascade_forward_offset` (`float`)

### `GeometryInstance3D.GIMode`
- `GI_MODE_DISABLED`
- `GI_MODE_STATIC` — voxelized into HDDAGI static cascades (required for Terrain3D and static architecture!)
- `GI_MODE_DYNAMIC` — receives HDDAGI without voxelizing into static cascades
- `GI_MODE_RIGID` — **Nekodot extension**: moving rigid meshes injected dynamically via HDDAGI's `rigid_cache` without triggering full static cascade revoxelization

### Key `ProjectSettings`
- **GI Resolution under Temporal Upscaling**:
  - `rendering/global_illumination/gi/use_half_resolution` (`false`)
  - `rendering/global_illumination/gi/full_resolution_with_temporal_upscaling` (`true`) — when `use_half_resolution = true`, keeping this `true` avoids double-downsampling GI (quarter-res) when DLSS / FSR2 / TAA scaling is active; set `false` if you explicitly want half-res GI even under DLSS/FSR2.
- **HDDAGI Core & World Probes**:
  - `rendering/global_illumination/hddagi/frames_to_converge` (`0..4`, default `1 = 12 frames`)
  - `rendering/global_illumination/hddagi/frames_to_update_lights` (`0..4`, default `2`)
  - `rendering/global_illumination/hddagi/frames_to_update_inactive_probes` (`0..3`, default `3`)
  - `rendering/global_illumination/hddagi/reflection_quality`: `0 = Full Trace`, `1 = Probe Only`, `2 = Disabled`
  - `rendering/global_illumination/hddagi/reflection_half_resolution` (`false`)
  - `rendering/global_illumination/hddagi/world_probe_validity` (`false`), `light_region_culling` (`true`), `fast_light_updates` (`true`)
  - `rendering/global_illumination/hddagi/world_probe_history_mode` (`0 = Ring`, `1 = EMA`), `world_probe_light_response` (`0.25`)
- **HDDAGI Screen Probes**:
  - `rendering/global_illumination/hddagi/screen_probe_spacing` (`16..32`, default `16`), `screen_probe_candidate_count` (`1..8`, default `1`)
  - `rendering/global_illumination/hddagi/screen_probe_directional_adaptive` (`false`), `screen_probe_importance_sampling` (`false`), `screen_probe_uniform_placement_jitter` (`true`)
  - `rendering/global_illumination/hddagi/screen_probe_denoiser_quality` (`0 = Low`, `1 = Medium`, `2 = High`)
  - `rendering/global_illumination/hddagi/screen_probe_detail_trace` (`false`), `screen_probe_detail_trace_quality` (`0 = High`, `1 = Balanced`, `2 = Performance`)
  - `rendering/global_illumination/hddagi/screen_probe_diffuse_max_history_frames` (`64`), `screen_probe_specular_max_history_frames` (`64`)
  - `rendering/global_illumination/hddagi/screen_probe_specular_reflections` (`false`)
  - `rendering/global_illumination/hddagi/screen_probe_short_range_ao` (`false`), `radius` (`0.3m`), `intensity` (`0.6`)

### Terrain3D Compatibility Note
HDDAGI voxelizes via 3-axis GPU rasterization executing the material's `vertex()` and `fragment()` shaders, so **Terrain3D works natively** (including heightmap displacement, multi-texture splatting, and holes) as long as Terrain3D uses `GI_MODE_STATIC`. Pair with `dynamic_gi_screen_probes_enabled = true` and a dark sky ground color to avoid thin-heightfield light leaks.

---

## 2. Lighting & Shadow Extensions

- **`AreaLight3D`** (inherits `Light3D`): Native rectangular area light supported in Forward+ (clustered LTC shading + paraboloid shadow maps), `LocalVolume3D`, and Path Tracing (spherical rect MIS).
- **Screen-Space Contact Shadows**:
  - `rendering/lights_and_shadows/contact_shadow/enabled` (`false`)
  - `rendering/lights_and_shadows/contact_shadow/shadow_length` (`0 = Short`, `1 = Medium`, `2 = Long`)
  - `rendering/lights_and_shadows/contact_shadow/surface_thickness` (`0.01`)
- **Multi-Bounce Occlusion**:
  - `rendering/lights_and_shadows/multi_bounce_occlusion/enabled` (`false`)
- **Positional Shadow Atlas Caching**: Static `OmniLight3D` shadow atlas faces are cached across frames when neither the light nor intersecting shadow casters move, significantly reducing shadow redraw cost in scenes with many static point lights.
