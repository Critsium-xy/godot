# Project Engine Context

This project uses the custom **Nekodot** engine (modified Godot 4.8 Forward+ with HWRT, unified UPDATE_AFTER_BIND bindless textures, Path Tracing, NVIDIA Streamline DLSS / DLSS-RR / Reflex, HDDAGI + Screen Probes, `AtmosphereSkyMaterial`, `VolumetricCloud`, `LocalVolume3D`, `AreaLight3D`, `texture_streaming`, `voxel`, and `godotsteam`).

- **Editor binary**: `C:\Users\Ccrit\Documents\Godot\Source\nekodot\godot\bin\nekodot\godot.windows.editor.x86_64.exe`
- **Before configuring rendering, lighting, GI, clouds, raytracing, DLSS, or custom modules**:
  1. Activate and read the global `nekodot-engine` skill (`~/.gemini/config/skills/nekodot-engine/SKILL.md`).
  2. When the editor is running with `godot-mcp`, use `godot_docs` to check live ClassDB properties/enums instead of assuming vanilla Godot 4.x limits.
