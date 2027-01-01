#include "terrain_3d_rt_proxy.h"

#include "core/config/project_settings.h"
#include "core/os/os.h"
#include "scene/3d/camera_3d.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/environment.h"

#include "terrain_3d.h"
#include "terrain_3d_assets.h"
#include "terrain_3d_data.h"
#include "terrain_3d_region.h"
#include "terrain_3d_texture_asset.h"
#include "terrain_3d_util.h"

#include <cmath>

Terrain3DRTProxy::~Terrain3DRTProxy() {
	destroy();
}

void Terrain3DRTProxy::initialize(Terrain3D *p_terrain) {
	if (_terrain != p_terrain) {
		destroy();
		_terrain = p_terrain;
	}
	mark_all_dirty(true);
}

void Terrain3DRTProxy::_flush_deferred_frees(bool p_force_all) {
	if (_deferred_free_meshes.is_empty()) {
		return;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	for (int i = _deferred_free_meshes.size() - 1; i >= 0; i--) {
		_deferred_free_meshes.write[i].frames_left--;
		if (p_force_all || _deferred_free_meshes[i].frames_left <= 0) {
			if (rs && _deferred_free_meshes[i].mesh_rid.is_valid()) {
				rs->free_rid(_deferred_free_meshes[i].mesh_rid);
			}
			_deferred_free_meshes.remove_at(i);
		}
	}
}

void Terrain3DRTProxy::_free_proxy(RegionProxy &r_proxy) {
	RenderingServer *rs = RenderingServer::get_singleton();
	if (rs) {
		if (r_proxy.instance_rid.is_valid()) {
			rs->free_rid(r_proxy.instance_rid);
		}
		if (r_proxy.mesh_rid.is_valid()) {
			rs->free_rid(r_proxy.mesh_rid);
		}
	}
	r_proxy.instance_rid = RID();
	r_proxy.mesh_rid = RID();
	r_proxy.material.unref();
	r_proxy.albedo_texture.unref();
}

void Terrain3DRTProxy::destroy() {
	for (KeyValue<Vector2i, RegionProxy> &E : _proxies) {
		_free_proxy(E.value);
	}
	_proxies.clear();
	_flush_deferred_frees(true);
	_dirty_regions.clear();
	_texture_palette.clear();
	_area_dirty_until_msec = 0;
	_all_dirty = false;
	_texture_palette_dirty = true;
	_terrain = nullptr;
}

void Terrain3DRTProxy::set_enabled(bool p_enabled) {
	if (_enabled == p_enabled) {
		return;
	}
	_enabled = p_enabled;
	if (!_enabled) {
		for (KeyValue<Vector2i, RegionProxy> &E : _proxies) {
			_free_proxy(E.value);
		}
		_proxies.clear();
		_dirty_regions.clear();
		_all_dirty = false;
	} else {
		mark_all_dirty(true);
	}
}

void Terrain3DRTProxy::set_cast_shadows(bool p_enabled) {
	if (_cast_shadows == p_enabled) {
		return;
	}
	_cast_shadows = p_enabled;
	sync_shadow_casting();
}

void Terrain3DRTProxy::set_resolution(int p_resolution) {
	int clamped = CLAMP(p_resolution, 16, 256);
	if (_resolution == clamped) {
		return;
	}
	_resolution = clamped;
	mark_all_dirty(false);
}

void Terrain3DRTProxy::mark_all_dirty(bool p_palette_dirty) {
	_all_dirty = true;
	if (p_palette_dirty) {
		_texture_palette_dirty = true;
	}
}

void Terrain3DRTProxy::mark_region_dirty(const Vector2i &p_region_loc) {
	_dirty_regions.insert(p_region_loc);
	if (OS::get_singleton()) {
		_area_dirty_until_msec = OS::get_singleton()->get_ticks_msec() + 200;
	}
}

void Terrain3DRTProxy::mark_area_dirty(const Vector3 &p_global_pos, real_t p_radius) {
	if (!_terrain || !_terrain->get_data()) {
		return;
	}
	Terrain3DData *data = _terrain->get_data();
	const real_t region_world_size = real_t(_terrain->get_region_size()) * _terrain->get_vertex_spacing();
	if (region_world_size <= 0.0f) {
		return;
	}
	const real_t r = MAX(p_radius, _terrain->get_vertex_spacing() * 64.0f);
	const int min_x = (int)std::floor((p_global_pos.x - r) / region_world_size);
	const int max_x = (int)std::floor((p_global_pos.x + r) / region_world_size);
	const int min_z = (int)std::floor((p_global_pos.z - r) / region_world_size);
	const int max_z = (int)std::floor((p_global_pos.z + r) / region_world_size);
	bool any_marked = false;
	for (int rz = min_z; rz <= max_z; rz++) {
		for (int rx = min_x; rx <= max_x; rx++) {
			Vector2i loc(rx, rz);
			if (data->has_region(loc)) {
				_dirty_regions.insert(loc);
				any_marked = true;
			}
		}
	}
	if (any_marked && OS::get_singleton()) {
		_area_dirty_until_msec = OS::get_singleton()->get_ticks_msec() + 200;
	}
}

bool Terrain3DRTProxy::_is_raytracing_active() const {
	ProjectSettings *ps = ProjectSettings::get_singleton();
	if (ps && ps->has_setting("rendering/raytracing/enabled") && bool(ps->get_setting("rendering/raytracing/enabled"))) {
		return true;
	}
	if (_terrain && _terrain->is_inside_tree()) {
		Ref<World3D> world = _terrain->get_world_3d();
		if (world.is_valid()) {
			Ref<Environment> env = world->get_environment();
			if (env.is_valid() && env->is_pathtracing_enabled()) {
				return true;
			}
			Ref<Environment> fallback_env = world->get_fallback_environment();
			if (fallback_env.is_valid() && fallback_env->is_pathtracing_enabled()) {
				return true;
			}
		}
		Camera3D *cam = _terrain->get_camera();
		if (cam) {
			Ref<Environment> cam_env = cam->get_environment();
			if (cam_env.is_valid() && cam_env->is_pathtracing_enabled()) {
				return true;
			}
		}
	}
	return false;
}

void Terrain3DRTProxy::ensure_texture_palette() {
	if (!_enabled || !_terrain) {
		return;
	}
	if (_texture_palette_dirty) {
		_rebuild_texture_palette();
	}
}

void Terrain3DRTProxy::_rebuild_texture_palette() {
	_texture_palette_dirty = false;
	if (!_terrain || _terrain->get_assets().is_null()) {
		_texture_palette.clear();
		return;
	}
	Ref<Terrain3DAssets> assets = _terrain->get_assets();
	const int tex_count = assets->get_texture_count();
	// When free_editor_textures clears the CPU texture list at runtime, preserve the
	// previously cached palette as long as the GPU texture array is still live.
	if (tex_count == 0 && assets->get_generated_array_size() > 0 && !_texture_palette.is_empty()) {
		return;
	}
	_texture_palette.clear();
	_texture_palette.resize(tex_count);
	for (int i = 0; i < tex_count; i++) {
		// Store palette entries in linear space for accurate blending during albedo baking.
		Color c = Color(0.5f, 0.5f, 0.5f, 1.0f).srgb_to_linear();
		Ref<Terrain3DTextureAsset> ta = assets->get_texture_asset(i);
		if (ta.is_valid()) {
			c = ta->get_albedo_color().srgb_to_linear();
			Ref<Texture2D> albedo_tex = ta->get_albedo_texture();
			if (albedo_tex.is_valid()) {
				Ref<Image> img = albedo_tex->get_image();
				if (img.is_valid() && !img->is_empty()) {
					// Sample a small 4x4 grid to approximate average texture albedo quickly.
					Ref<Image> sample_img = img;
					if (sample_img->is_compressed()) {
						sample_img = sample_img->duplicate();
						if (sample_img->decompress() != OK) {
							sample_img.unref();
						}
					}
					if (sample_img.is_valid()) {
						const int w = sample_img->get_width();
						const int h = sample_img->get_height();
						Color avg(0.0f, 0.0f, 0.0f, 0.0f);
						int samples = 0;
						for (int sy = 0; sy < 4; sy++) {
							for (int sx = 0; sx < 4; sx++) {
								int px = CLAMP((sx * w) / 4 + w / 8, 0, w - 1);
								int py = CLAMP((sy * h) / 4 + h / 8, 0, h - 1);
								Color p = sample_img->get_pixel(px, py).srgb_to_linear();
								avg.r += p.r;
								avg.g += p.g;
								avg.b += p.b;
								samples++;
							}
						}
						if (samples > 0) {
							c.r *= avg.r / float(samples);
							c.g *= avg.g / float(samples);
							c.b *= avg.b / float(samples);
						}
					}
				}
			}
		}
		_texture_palette.write[i] = c;
	}
}

void Terrain3DRTProxy::_sync_region_list() {
	if (!_terrain || !_terrain->get_data()) {
		return;
	}
	Terrain3DData *data = _terrain->get_data();
	TypedArray<Vector2i> locs = data->get_region_locations();

	HashSet<Vector2i> active_locs;
	for (int i = 0; i < locs.size(); i++) {
		Vector2i loc = locs[i];
		active_locs.insert(loc);
		if (_all_dirty || !_proxies.has(loc)) {
			_dirty_regions.insert(loc);
		}
	}

	// Remove proxies for deleted/unloaded regions.
	Vector<Vector2i> to_remove;
	for (const KeyValue<Vector2i, RegionProxy> &E : _proxies) {
		if (!active_locs.has(E.key)) {
			to_remove.push_back(E.key);
		}
	}
	for (const Vector2i &loc : to_remove) {
		_free_proxy(_proxies[loc]);
		_proxies.erase(loc);
		_dirty_regions.erase(loc);
	}

	_all_dirty = false;
}

void Terrain3DRTProxy::_build_region_proxy(const Vector2i &p_region_loc) {
	if (!_terrain || !_terrain->get_data() || !_terrain->is_inside_tree()) {
		return;
	}
	Terrain3DData *data = _terrain->get_data();
	const Terrain3DRegion *region = data->get_region_ptr(p_region_loc);
	if (!region || region->is_deleted()) {
		if (_proxies.has(p_region_loc)) {
			_free_proxy(_proxies[p_region_loc]);
			_proxies.erase(p_region_loc);
		}
		return;
	}

	Ref<Image> height_map = region->get_height_map();
	if (height_map.is_null() || height_map->is_empty()) {
		return;
	}

	const int region_size = _terrain->get_region_size();
	const real_t spacing = _terrain->get_vertex_spacing();
	const real_t region_world_size = real_t(region_size) * spacing;
	const real_t origin_x = real_t(p_region_loc.x) * region_world_size;
	const real_t origin_z = real_t(p_region_loc.y) * region_world_size;

	const int grid_res = MIN(_resolution, region_size);
	const int verts_per_side = grid_res + 1;
	const int vert_count = verts_per_side * verts_per_side;
	const real_t cell_world = region_world_size / real_t(grid_res);

	PackedVector3Array vertices;
	PackedVector3Array normals;
	PackedVector2Array uvs;
	PackedInt32Array indices;
	vertices.resize(vert_count);
	normals.resize(vert_count);
	uvs.resize(vert_count);

	Vector<uint8_t> valid_vert;
	valid_vert.resize(vert_count);

	Vector3 *v_ptr = vertices.ptrw();
	Vector3 *n_ptr = normals.ptrw();
	Vector2 *uv_ptr = uvs.ptrw();
	uint8_t *val_ptr = valid_vert.ptrw();

	auto sample_height = [&](real_t wx, real_t wz) -> real_t {
		real_t h = data->get_height(Vector3(wx, 0.0f, wz));
		if (std::isnan(h)) {
			// Fallback to local region heightmap clamped at border
			int px = CLAMP((int)std::floor((wx - origin_x) / spacing), 0, region_size - 1);
			int pz = CLAMP((int)std::floor((wz - origin_z) / spacing), 0, region_size - 1);
			h = height_map->get_pixel(px, pz).r;
		}
		return h;
	};

	// Direct float buffer pointer for O(1) interior height reads during conservative min-height sampling.
	PackedByteArray hm_bytes;
	const float *hm_ptr = nullptr;
	if (height_map->get_format() == Image::FORMAT_RF && height_map->get_width() == region_size && height_map->get_height() == region_size) {
		hm_bytes = height_map->get_data();
		if (hm_bytes.size() >= region_size * region_size * (int)sizeof(float)) {
			hm_ptr = reinterpret_cast<const float *>(hm_bytes.ptr());
		}
	}

	// Conservative minimum-height sampling radius (in heightmap texels) so the proxy triangles
	// stay strictly beneath the higher-resolution rasterized clipmap surface, preventing
	// RT shadow / RTAO proxy self-intersection acne on concave slopes and ridges.
	const int texels_per_cell = MAX(1, (int)std::ceil(real_t(region_size) / real_t(grid_res)));
	const int min_radius_texels = (grid_res < region_size) ? MAX(1, (texels_per_cell + 1) / 2) : 0;
	const int min_stride = MAX(1, min_radius_texels / 4);
	const real_t conservative_bias = (grid_res < region_size) ? (0.02f * cell_world) : 0.0f;

	for (int gz = 0; gz < verts_per_side; gz++) {
		const real_t v = real_t(gz) / real_t(grid_res);
		const real_t wz = origin_z + real_t(gz) * cell_world;
		const int base_pz = (int)std::floor((wz - origin_z) / spacing);
		for (int gx = 0; gx < verts_per_side; gx++) {
			const real_t u = real_t(gx) / real_t(grid_res);
			const real_t wx = origin_x + real_t(gx) * cell_world;
			const int base_px = (int)std::floor((wx - origin_x) / spacing);
			const int idx = gz * verts_per_side + gx;

			const real_t h = sample_height(wx, wz);
			if (std::isnan(h)) {
				v_ptr[idx] = Vector3(wx, 0.0f, wz);
				n_ptr[idx] = Vector3(0.0f, 1.0f, 0.0f);
				uv_ptr[idx] = Vector2(u, v);
				val_ptr[idx] = 0;
				continue;
			}

			real_t h_min = h;
			if (min_radius_texels > 0) {
				for (int dz = -min_radius_texels; dz <= min_radius_texels; dz += min_stride) {
					const int pz = base_pz + dz;
					const bool pz_in = (hm_ptr != nullptr && pz >= 0 && pz < region_size);
					const int row_offset = pz * region_size;
					for (int dx = -min_radius_texels; dx <= min_radius_texels; dx += min_stride) {
						if (dx == 0 && dz == 0) {
							continue;
						}
						real_t sh;
						const int px = base_px + dx;
						if (pz_in && px >= 0 && px < region_size) {
							sh = hm_ptr[row_offset + px];
						} else {
							sh = sample_height(wx + real_t(dx) * spacing, wz + real_t(dz) * spacing);
						}
						if (!std::isnan(sh) && sh < h_min) {
							h_min = sh;
						}
					}
				}
				h_min -= conservative_bias;
			}

			// Compute smooth shading normal from the true heightfield rather than the conservative min-height.
			const real_t hl = sample_height(wx - cell_world, wz);
			const real_t hr = sample_height(wx + cell_world, wz);
			const real_t hd = sample_height(wx, wz - cell_world);
			const real_t hu = sample_height(wx, wz + cell_world);
			const real_t dx = (std::isnan(hr) ? h : hr) - (std::isnan(hl) ? h : hl);
			const real_t dz = (std::isnan(hu) ? h : hu) - (std::isnan(hd) ? h : hd);
			Vector3 normal(-dx, 2.0f * cell_world, -dz);
			normal.normalize();

			v_ptr[idx] = Vector3(wx, h_min, wz);
			n_ptr[idx] = normal;
			uv_ptr[idx] = Vector2(u, v);
			val_ptr[idx] = 1;
		}
	}

	Ref<Image> control_map = region->get_control_map();
	indices.reserve(grid_res * grid_res * 6);
	for (int gz = 0; gz < grid_res; gz++) {
		for (int gx = 0; gx < grid_res; gx++) {
			// Skip cells marked as holes in the control map.
			if (control_map.is_valid() && !control_map->is_empty()) {
				int cx = CLAMP((int)((real_t(gx) + 0.5f) * real_t(region_size) / real_t(grid_res)), 0, region_size - 1);
				int cz = CLAMP((int)((real_t(gz) + 0.5f) * real_t(region_size) / real_t(grid_res)), 0, region_size - 1);
				uint32_t ctrl = as_uint(control_map->get_pixel(cx, cz).r);
				if (is_hole(ctrl)) {
					continue;
				}
			}

			const int i00 = gz * verts_per_side + gx;
			const int i10 = i00 + 1;
			const int i01 = i00 + verts_per_side;
			const int i11 = i01 + 1;

			if (!val_ptr[i00] || !val_ptr[i10] || !val_ptr[i01] || !val_ptr[i11]) {
				continue;
			}

			// Winding order matching upward (+Y) normal in Godot right-handed coordinates.
			indices.push_back(i00);
			indices.push_back(i10);
			indices.push_back(i01);

			indices.push_back(i10);
			indices.push_back(i11);
			indices.push_back(i01);
		}
	}

	if (indices.is_empty()) {
		if (_proxies.has(p_region_loc)) {
			_free_proxy(_proxies[p_region_loc]);
			_proxies.erase(p_region_loc);
		}
		return;
	}

	// Bake lightweight region albedo texture for HWRT / Path Tracing hit lighting.
	const int tex_res = MIN(_albedo_tex_size, region_size);
	Ref<Image> albedo_img = Image::create_empty(tex_res, tex_res, false, Image::FORMAT_RGBA8);
	Ref<Image> color_map = region->get_color_map();
	const bool has_color = color_map.is_valid() && !color_map->is_empty();
	const bool has_ctrl = control_map.is_valid() && !control_map->is_empty();
	const int palette_size = _texture_palette.size();

	float avg_roughness = 0.0f;
	int rough_samples = 0;

	for (int ty = 0; ty < tex_res; ty++) {
		int py = CLAMP((int)((real_t(ty) + 0.5f) * real_t(region_size) / real_t(tex_res)), 0, region_size - 1);
		for (int tx = 0; tx < tex_res; tx++) {
			int px = CLAMP((int)((real_t(tx) + 0.5f) * real_t(region_size) / real_t(tex_res)), 0, region_size - 1);

			Color tex_col = Color(0.45f, 0.45f, 0.45f, 1.0f).srgb_to_linear();
			if (has_ctrl && palette_size > 0) {
				uint32_t ctrl = as_uint(control_map->get_pixel(px, py).r);
				int base_id = CLAMP((int)get_base(ctrl), 0, palette_size - 1);
				int over_id = CLAMP((int)get_overlay(ctrl), 0, palette_size - 1);
				float blend = float(get_blend(ctrl)) / 255.0f;
				tex_col = _texture_palette[base_id].lerp(_texture_palette[over_id], blend);
			}
			if (has_color) {
				Color cm = color_map->get_pixel(px, py);
				Color cm_lin = cm.srgb_to_linear();
				tex_col.r *= cm_lin.r;
				tex_col.g *= cm_lin.g;
				tex_col.b *= cm_lin.b;
				// Terrain3D packs roughness modifier into color_map.a (0.5 = neutral).
				avg_roughness += CLAMP(0.85f + (cm.a - 0.5f) * 0.7f, 0.25f, 1.0f);
				rough_samples++;
			}
			tex_col = tex_col.linear_to_srgb();
			tex_col.a = 1.0f;
			albedo_img->set_pixel(tx, ty, tex_col);
		}
	}

	const float region_roughness = (rough_samples > 0) ? (avg_roughness / float(rough_samples)) : 0.85f;

	RegionProxy &proxy = _proxies[p_region_loc];
	RenderingServer *rs = RenderingServer::get_singleton();

	if (proxy.albedo_texture.is_null()) {
		proxy.albedo_texture = ImageTexture::create_from_image(albedo_img);
	} else if (proxy.albedo_texture->get_size() == albedo_img->get_size()) {
		proxy.albedo_texture->update(albedo_img);
	} else {
		proxy.albedo_texture->set_image(albedo_img);
	}

	if (proxy.material.is_null()) {
		proxy.material.instantiate();
		proxy.material->set_metallic(0.0f);
		proxy.material->set_specular(0.35f);
		proxy.material->set_texture(BaseMaterial3D::TEXTURE_ALBEDO, proxy.albedo_texture);
	}
	proxy.material->set_roughness(region_roughness);

	// Create a fresh mesh and atomically swap it on the instance, deferring destruction of the
	// previous mesh (and its static BLAS / GPU buffers) by several frames so in-flight RT/RDG
	// references can never dangle.
	RID old_mesh = proxy.mesh_rid;
	RID new_mesh = rs->mesh_create();

	Array arrays;
	arrays.resize(RSE::ARRAY_MAX);
	arrays[RSE::ARRAY_VERTEX] = vertices;
	arrays[RSE::ARRAY_NORMAL] = normals;
	arrays[RSE::ARRAY_TEX_UV] = uvs;
	arrays[RSE::ARRAY_INDEX] = indices;
	rs->mesh_add_surface_from_arrays(new_mesh, RSE::PRIMITIVE_TRIANGLES, arrays);
	proxy.mesh_rid = new_mesh;

	if (!proxy.instance_rid.is_valid()) {
		proxy.instance_rid = rs->instance_create();
		rs->instance_set_base(proxy.instance_rid, proxy.mesh_rid);
		rs->instance_geometry_set_flag(proxy.instance_rid, RSE::INSTANCE_FLAG_RAYTRACING_ONLY, true);
		rs->instance_geometry_set_material_override(proxy.instance_rid, proxy.material->get_rid());
		if (_terrain->get_world_3d().is_valid()) {
			rs->instance_set_scenario(proxy.instance_rid, _terrain->get_world_3d()->get_scenario());
		}
	} else {
		rs->instance_set_base(proxy.instance_rid, proxy.mesh_rid);
	}

	if (old_mesh.is_valid()) {
		DeferredMeshFree df;
		df.mesh_rid = old_mesh;
		df.frames_left = 4;
		_deferred_free_meshes.push_back(df);
	}

	const RSE::ShadowCastingSetting shadows = _cast_shadows ? _terrain->get_cast_shadows() : RSE::SHADOW_CASTING_SETTING_OFF;
	rs->instance_geometry_set_cast_shadows_setting(proxy.instance_rid, shadows);
	const GeometryInstance3D::GIMode gi_mode = _terrain->get_gi_mode();
	rs->instance_geometry_set_flag(proxy.instance_rid, RSE::INSTANCE_FLAG_USE_BAKED_LIGHT, gi_mode == GeometryInstance3D::GI_MODE_STATIC);
	rs->instance_geometry_set_flag(proxy.instance_rid, RSE::INSTANCE_FLAG_USE_DYNAMIC_GI, gi_mode == GeometryInstance3D::GI_MODE_DYNAMIC || gi_mode == GeometryInstance3D::GI_MODE_RIGID);
	rs->instance_set_layer_mask(proxy.instance_rid, _terrain->get_render_layers());
	rs->instance_set_visible(proxy.instance_rid, _enabled && _terrain->is_visible_in_tree());
	rs->instance_set_transform(proxy.instance_rid, _terrain->get_global_transform());
}

void Terrain3DRTProxy::sync_visibility() {
	if (!_terrain || _proxies.is_empty()) {
		return;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	const bool vis = _enabled && _terrain->is_visible_in_tree();
	for (const KeyValue<Vector2i, RegionProxy> &E : _proxies) {
		if (E.value.instance_rid.is_valid()) {
			rs->instance_set_visible(E.value.instance_rid, vis);
		}
	}
}

void Terrain3DRTProxy::sync_shadow_casting() {
	if (!_terrain || _proxies.is_empty()) {
		return;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	const RSE::ShadowCastingSetting shadows = _cast_shadows ? _terrain->get_cast_shadows() : RSE::SHADOW_CASTING_SETTING_OFF;
	for (const KeyValue<Vector2i, RegionProxy> &E : _proxies) {
		if (E.value.instance_rid.is_valid()) {
			rs->instance_geometry_set_cast_shadows_setting(E.value.instance_rid, shadows);
		}
	}
}

void Terrain3DRTProxy::sync_gi_mode() {
	if (!_terrain || _proxies.is_empty()) {
		return;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	const GeometryInstance3D::GIMode gi_mode = _terrain->get_gi_mode();
	const bool use_baked = (gi_mode == GeometryInstance3D::GI_MODE_STATIC);
	const bool use_dynamic = (gi_mode == GeometryInstance3D::GI_MODE_DYNAMIC || gi_mode == GeometryInstance3D::GI_MODE_RIGID);
	for (const KeyValue<Vector2i, RegionProxy> &E : _proxies) {
		if (E.value.instance_rid.is_valid()) {
			rs->instance_geometry_set_flag(E.value.instance_rid, RSE::INSTANCE_FLAG_USE_BAKED_LIGHT, use_baked);
			rs->instance_geometry_set_flag(E.value.instance_rid, RSE::INSTANCE_FLAG_USE_DYNAMIC_GI, use_dynamic);
		}
	}
}

void Terrain3DRTProxy::sync_render_layers() {
	if (!_terrain || _proxies.is_empty()) {
		return;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	const uint32_t layers = _terrain->get_render_layers();
	for (const KeyValue<Vector2i, RegionProxy> &E : _proxies) {
		if (E.value.instance_rid.is_valid()) {
			rs->instance_set_layer_mask(E.value.instance_rid, layers);
		}
	}
}

void Terrain3DRTProxy::sync_scenario() {
	if (!_terrain || _proxies.is_empty()) {
		return;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	RID scenario = (_terrain->is_inside_tree() && _terrain->get_world_3d().is_valid()) ? _terrain->get_world_3d()->get_scenario() : RID();
	for (const KeyValue<Vector2i, RegionProxy> &E : _proxies) {
		if (E.value.instance_rid.is_valid()) {
			rs->instance_set_scenario(E.value.instance_rid, scenario);
		}
	}
}

void Terrain3DRTProxy::update(int p_max_rebuilds) {
	_flush_deferred_frees(false);

	if (!_enabled || !_terrain || !_terrain->is_inside_tree() || !_terrain->get_data()) {
		return;
	}
	if (!_is_raytracing_active()) {
		if (!_proxies.is_empty()) {
			for (KeyValue<Vector2i, RegionProxy> &E : _proxies) {
				_free_proxy(E.value);
			}
			_proxies.clear();
			_dirty_regions.clear();
			_all_dirty = true;
		}
		return;
	}
	if (_texture_palette_dirty) {
		_rebuild_texture_palette();
	}
	if (_all_dirty) {
		_sync_region_list();
		_area_dirty_until_msec = 0;
	}
	if (_dirty_regions.is_empty()) {
		return;
	}
	if (_area_dirty_until_msec > 0 && OS::get_singleton() && OS::get_singleton()->get_ticks_msec() < _area_dirty_until_msec) {
		return;
	}
	_area_dirty_until_msec = 0;

	int built = 0;
	Vector<Vector2i> completed;
	for (const Vector2i &loc : _dirty_regions) {
		_build_region_proxy(loc);
		completed.push_back(loc);
		built++;
		if (p_max_rebuilds > 0 && built >= p_max_rebuilds) {
			break;
		}
	}
	for (const Vector2i &loc : completed) {
		_dirty_regions.erase(loc);
	}
}
