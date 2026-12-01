# Bundled Custom Modules in Nekodot

Nekodot compiles several major modules directly into the engine binary (no GDExtension install needed).

## 1. `voxel` (`zylann/godot_voxel`)
- **Version**: Synced to upstream `master` (`4b29b078`, post-v1.7, including `#905` shutdown fix, `#906` `VoxelGeneratorGraph` `use_xz_caching` fix, `#909` base `save_modified_blocks`, `#913` CPU detail normal map RGBA8 fix).
- **Key Nodes & Resources**:
  - `VoxelTerrain` (fixed LOD blocky/smooth worlds), `VoxelLodTerrain` (variable LOD Transvoxel/smooth large worlds), `VoxelViewer`, `VoxelInstancer`.
  - `VoxelBuffer` (`CHANNEL_TYPE`, `CHANNEL_SDF`, `CHANNEL_COLOR`, `CHANNEL_INDICES`, `CHANNEL_WEIGHTS`), `VoxelTool` / `VoxelToolTerrain` / `VoxelToolLodTerrain`.
  - `VoxelGeneratorGraph` (CPU & GPU compute block generation), `VoxelGeneratorNoise2D`, `VoxelGeneratorImage`, `VoxelStreamSQLite` / `VoxelStreamRegionFiles`.
  - `VoxelMesherBlocky`, `VoxelMesherTransvoxel`, `VoxelMesherCubes`, `VoxelMeshSDF`.
- Use `godot_docs` to inspect exact properties/methods on any `Voxel*` class.

## 2. `texture_streaming`
Built-in runtime texture mipmap streaming system integrated directly with `TextureStorage` (`texture_replace_rid` + `rt_texture_replace_epoch`, seamlessly compatible with HWRT/Path Tracing `BindlessBlock`).

### `ProjectSettings`
- `rendering/textures/streaming/enabled` (`false`, restart required)
- `rendering/textures/streaming/memory_budget_enabled` (`false`)
- `rendering/textures/streaming/memory_budget_mb` (`512`)
- `rendering/textures/streaming/max_ops_per_second` (`200`)
- `rendering/textures/streaming/min_lod` (`0..13`, default `0`), `max_lod` (`0..13`, default `3`)
- `rendering/textures/streaming/inactivity_decay_rate_ms` (`5000`)

## 3. `godotsteam` & `godotsteam_multiplayer_peer`
Built-in Steamworks API (`Steam` singleton) and `SteamMultiplayerPeer` for P2P networking without external GDExtension binaries.

## 4. `objectdb_profiler`
Built-in ObjectDB leak/profiling module for diagnosing dangling `Object` instances during development and shutdown.
