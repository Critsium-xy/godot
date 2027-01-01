#pragma once

#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "scene/resources/image_texture.h"
#include "scene/resources/material.h"
#include "servers/rendering/rendering_server.h"

class Terrain3D;

/**
 * Generates and incrementally maintains per-region raytracing-only proxy meshes and baked
 * albedo materials so Terrain3D participates accurately in Nekodot's HWRT passes
 * (RT Shadows, RT Reflections, RTAO, RTGI) and Path Tracing while keeping the GPU clipmap
 * for Forward+ rasterization and HDDAGI voxelization.
 */
class Terrain3DRTProxy {
private:
	struct RegionProxy {
		RID mesh_rid;
		RID instance_rid;
		Ref<ImageTexture> albedo_texture;
		Ref<StandardMaterial3D> material;
	};

	Terrain3D *_terrain = nullptr;
	bool _enabled = true;
	bool _cast_shadows = true;
	int _resolution = 64;
	int _albedo_tex_size = 128;

	struct DeferredMeshFree {
		RID mesh_rid;
		int frames_left = 4;
	};

	HashMap<Vector2i, RegionProxy> _proxies;
	HashSet<Vector2i> _dirty_regions;
	Vector<DeferredMeshFree> _deferred_free_meshes;
	uint64_t _area_dirty_until_msec = 0;
	bool _all_dirty = false;
	bool _texture_palette_dirty = true;
	Vector<Color> _texture_palette;

	bool _is_raytracing_active() const;
	void _rebuild_texture_palette();
	void _flush_deferred_frees(bool p_force_all);
	void _free_proxy(RegionProxy &r_proxy);
	void _build_region_proxy(const Vector2i &p_region_loc);
	void _sync_region_list();

public:
	Terrain3DRTProxy() = default;
	~Terrain3DRTProxy();

	void initialize(Terrain3D *p_terrain);
	void destroy();

	void set_enabled(bool p_enabled);
	bool is_enabled() const { return _enabled; }

	void set_cast_shadows(bool p_enabled);
	bool is_cast_shadows() const { return _cast_shadows; }

	void set_resolution(int p_resolution);
	int get_resolution() const { return _resolution; }

	void mark_all_dirty(bool p_palette_dirty = false);
	void mark_region_dirty(const Vector2i &p_region_loc);
	void mark_area_dirty(const Vector3 &p_global_pos, real_t p_radius = 64.0f);
	void ensure_texture_palette();

	void sync_visibility();
	void sync_shadow_casting();
	void sync_gi_mode();
	void sync_render_layers();
	void sync_scenario();

	void update(int p_max_rebuilds = 2);
};
