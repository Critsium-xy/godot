/**************************************************************************/
/*  hwrt_scene.cpp                                                        */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "hwrt_scene.h"

#include "core/config/project_settings.h"
#include "core/templates/hash_set.h"
#include "servers/rendering/renderer_geometry_instance.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"

using namespace RendererRD;

bool HWRTScene::is_supported() {
	RD *rd = RD::get_singleton();
	if (!rd) {
		return false;
	}
	return rd->has_feature(RD::SUPPORTS_RAY_QUERY) &&
			rd->has_feature(RD::SUPPORTS_BUFFER_DEVICE_ADDRESS) &&
			rd->limit_get(RD::LIMIT_MAX_TEXTURES_PER_UNIFORM_SET) >= MAX_BINDLESS_TEXTURES &&
			rd->limit_get(RD::LIMIT_MAX_TEXTURES_PER_SHADER_STAGE) >= (MAX_BINDLESS_TEXTURES + 32);
}

void HWRTScene::_mesh_dependency_changed(Dependency::DependencyChangedNotification p_notification, DependencyTracker *p_tracker) {
	if (p_notification != Dependency::DEPENDENCY_CHANGED_MESH) {
		return;
	}
	CachedMesh *cached = static_cast<CachedMesh *>(p_tracker->userdata);
	if (!cached || !cached->owner) {
		return;
	}

	RD *rd = RD::get_singleton();
	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	if (!mesh_storage) {
		if (rd) {
			for (const KeyValue<uint64_t, SurfaceBLASEntry> &E : cached->surfaces) {
				if (E.value.blas.is_valid() && rd->acceleration_structure_is_valid(E.value.blas)) {
					rd->free_rid(E.value.blas);
				}
			}
		}
		cached->surfaces.clear();
		return;
	}

	LocalVector<uint64_t> stale_surfaces;
	for (const KeyValue<uint64_t, SurfaceBLASEntry> &E : cached->surfaces) {
		uint32_t surf_idx = uint32_t(E.key >> 32);
		MeshStorage::MeshSurfaceRTData rt_data;
		if (!mesh_storage->mesh_get_surface_rt_data(cached->mesh_rid, surf_idx, rt_data) ||
				rt_data.vertex_buffer != E.value.vertex_buffer ||
				rt_data.vertex_count != E.value.vertex_count ||
				rt_data.format != E.value.format ||
				(E.value.lod_index == 0 && (rt_data.index_buffer != E.value.index_buffer || rt_data.index_count != E.value.index_count))) {
			// If surface indices shifted (e.g. mesh_surface_remove), vertex_buffer may still be alive;
			// explicitly free any BLAS that RD did not auto-free to avoid VRAM leaks.
			if (rd && E.value.blas.is_valid() && rd->acceleration_structure_is_valid(E.value.blas)) {
				rd->free_rid(E.value.blas);
			}
			stale_surfaces.push_back(E.key);
		}
	}
	for (uint64_t surf_key : stale_surfaces) {
		cached->surfaces.erase(surf_key);
	}
}

void HWRTScene::_mesh_dependency_deleted(const RID &p_dependency, DependencyTracker *p_tracker) {
	CachedMesh *cached = static_cast<CachedMesh *>(p_tracker->userdata);
	if (!cached || !cached->owner) {
		return;
	}
	HWRTScene *scene = cached->owner;
	scene->mesh_blas_cache.erase(cached->mesh_rid);
	// MeshStorage::mesh_free() already freed vertex_buffer/index_buffer, which auto-freed all dependent BLASes in RD.
	memdelete(cached);
}

RID HWRTScene::_get_or_build_surface_blas(RID p_mesh, uint32_t p_surface_index, const MeshStorage::MeshSurfaceRTData &p_rt_data) {
	if (p_rt_data.primitive != RSE::PRIMITIVE_TRIANGLES || p_rt_data.is_2d || !p_rt_data.vertex_buffer.is_valid() || p_rt_data.vertex_count == 0) {
		return RID();
	}

	if (p_rt_data.index_buffer.is_valid()) {
		if (p_rt_data.index_count < 3 || (p_rt_data.index_count % 3) != 0) {
			return RID();
		}
	} else {
		if (p_rt_data.vertex_count < 3 || (p_rt_data.vertex_count % 3) != 0) {
			return RID();
		}
	}

	CachedMesh **cached_ptr = mesh_blas_cache.getptr(p_mesh);
	CachedMesh *cached = cached_ptr ? *cached_ptr : nullptr;
	if (!cached) {
		cached = memnew(CachedMesh);
		cached->mesh_rid = p_mesh;
		cached->owner = this;
		cached->dependency_tracker.userdata = cached;
		cached->dependency_tracker.changed_callback = _mesh_dependency_changed;
		cached->dependency_tracker.deleted_callback = _mesh_dependency_deleted;
		cached->dependency_tracker.update_begin();
		RSG::utilities->base_update_dependency(p_mesh, &cached->dependency_tracker);
		cached->dependency_tracker.update_end();
		mesh_blas_cache.insert(p_mesh, cached);
	}

	const uint64_t surf_lod_key = _make_surface_lod_key(p_surface_index, p_rt_data.lod_index);
	SurfaceBLASEntry *existing = cached->surfaces.getptr(surf_lod_key);
	if (existing &&
			existing->vertex_buffer == p_rt_data.vertex_buffer &&
			existing->index_buffer == p_rt_data.index_buffer &&
			existing->vertex_count == p_rt_data.vertex_count &&
			existing->index_count == p_rt_data.index_count &&
			existing->lod_index == p_rt_data.lod_index &&
			existing->format == p_rt_data.format &&
			existing->blas.is_valid() &&
			RD::get_singleton()->acceleration_structure_is_valid(existing->blas)) {
		return existing->blas;
	}
	if (existing && existing->blas.is_valid() && RD::get_singleton()->acceleration_structure_is_valid(existing->blas)) {
		RD::get_singleton()->free_rid(existing->blas);
		existing->blas = RID();
	}

	RD::AccelerationStructureGeometry geom;
	// Leave OPAQUE_BIT unset at BLAS level and control opaque/non-opaque per TLAS instance via
	// FORCE_OPAQUE / FORCE_NO_OPAQUE so material overrides share the same BLAS.
	geom.flags = RD::ACCELERATION_STRUCTURE_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT;
	geom.geometry.triangles.vertex_buffer = p_rt_data.vertex_buffer;
	geom.geometry.triangles.vertex_offset = 0;
	geom.geometry.triangles.vertex_stride = p_rt_data.position_stride;
	geom.geometry.triangles.vertex_count = p_rt_data.vertex_count;
	geom.geometry.triangles.vertex_format = p_rt_data.position_compressed ? RD::DATA_FORMAT_R16G16B16A16_UNORM : RD::DATA_FORMAT_R32G32B32_SFLOAT;
	if (p_rt_data.index_buffer.is_valid()) {
		geom.geometry.triangles.index_buffer = p_rt_data.index_buffer;
		geom.geometry.triangles.index_offset = 0;
		geom.geometry.triangles.index_count = p_rt_data.index_count;
	}

	RD::AccelerationStructureGeometry geoms[1] = { geom };
	RID blas = RD::get_singleton()->blas_create(Span<RD::AccelerationStructureGeometry>(geoms, 1), RD::ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT);
	if (!blas.is_valid()) {
		return RID();
	}

	Error err = RD::get_singleton()->blas_build(blas);
	if (err != OK) {
		RD::get_singleton()->free_rid(blas);
		return RID();
	}

	SurfaceBLASEntry entry;
	entry.blas = blas;
	entry.vertex_buffer = p_rt_data.vertex_buffer;
	entry.index_buffer = p_rt_data.index_buffer;
	entry.vertex_count = p_rt_data.vertex_count;
	entry.index_count = p_rt_data.index_count;
	entry.lod_index = p_rt_data.lod_index;
	entry.format = p_rt_data.format;
	cached->surfaces[surf_lod_key] = entry;

	return blas;
}

RID HWRTScene::_get_or_build_dynamic_surface_blas(RID p_mesh_instance, uint32_t p_surface_index, const MeshStorage::MeshSurfaceRTData &p_rt_data, bool p_allow_rebuild, bool &r_frozen_reuse) {
	r_frozen_reuse = false;
	if (p_rt_data.primitive != RSE::PRIMITIVE_TRIANGLES || p_rt_data.is_2d || !p_rt_data.vertex_buffer.is_valid() || p_rt_data.vertex_count == 0) {
		return RID();
	}

	if (p_rt_data.index_buffer.is_valid()) {
		if (p_rt_data.index_count < 3 || (p_rt_data.index_count % 3) != 0) {
			return RID();
		}
	} else {
		if (p_rt_data.vertex_count < 3 || (p_rt_data.vertex_count % 3) != 0) {
			return RID();
		}
	}

	RD *rd = RD::get_singleton();
	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	const uint64_t surf_lod_key = _make_surface_lod_key(p_surface_index, p_rt_data.lod_index);

	if (!p_allow_rebuild) {
		// Beyond max_dynamic_mesh_distance: reuse an already-built dynamic BLAS without rebuilding it.
		CachedDynamicMeshInstance *existing_mi = dynamic_blas_cache.getptr(p_mesh_instance);
		if (existing_mi) {
			existing_mi->last_used_frame = frame_counter;
			DynamicSurfaceBLASEntry *existing_surf = existing_mi->surfaces.getptr(surf_lod_key);
			if (existing_surf) {
				const DynamicSurfaceBLASEntry::BufferSlot &slot = existing_surf->slots[p_rt_data.buffer_slot & 1u];
				if (slot.blas[slot.active_blas].is_valid() &&
						rd->acceleration_structure_is_valid(slot.blas[slot.active_blas]) &&
						slot.vertex_buffer == p_rt_data.vertex_buffer &&
						slot.index_buffer == p_rt_data.index_buffer &&
						slot.vertex_count == p_rt_data.vertex_count &&
						slot.index_count == p_rt_data.index_count &&
						slot.lod_index == p_rt_data.lod_index &&
						slot.format == p_rt_data.format) {
					r_frozen_reuse = true;
					return slot.blas[slot.active_blas];
				}
			}
		}
		return RID();
	}

	CachedDynamicMeshInstance &cached = dynamic_blas_cache[p_mesh_instance];
	cached.mesh_instance_rid = p_mesh_instance;
	cached.last_used_frame = frame_counter;

	DynamicSurfaceBLASEntry &surf_entry = cached.surfaces[surf_lod_key];
	DynamicSurfaceBLASEntry::BufferSlot &slot = surf_entry.slots[p_rt_data.buffer_slot & 1u];

	if (slot.blas[slot.active_blas].is_valid() &&
			rd->acceleration_structure_is_valid(slot.blas[slot.active_blas]) &&
			slot.vertex_buffer == p_rt_data.vertex_buffer &&
			slot.index_buffer == p_rt_data.index_buffer &&
			slot.vertex_count == p_rt_data.vertex_count &&
			slot.index_count == p_rt_data.index_count &&
			slot.lod_index == p_rt_data.lod_index &&
			slot.format == p_rt_data.format) {
		if (slot.built_deform_version != p_rt_data.deform_version) {
			// Cycle through DYNAMIC_BLAS_RING_SLOTS so we never rebuild a BLAS while an earlier
			// viewport or in-flight GPU frame (up to 3 frames in flight) could still be tracing against it.
			uint32_t next_idx = (slot.active_blas + 1u) % DYNAMIC_BLAS_RING_SLOTS;
			if (!slot.blas[next_idx].is_valid() || !rd->acceleration_structure_is_valid(slot.blas[next_idx])) {
				RD::AccelerationStructureGeometry geom;
				geom.flags = RD::ACCELERATION_STRUCTURE_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT;
				geom.geometry.triangles.vertex_buffer = p_rt_data.vertex_buffer;
				geom.geometry.triangles.vertex_offset = 0;
				geom.geometry.triangles.vertex_stride = p_rt_data.position_stride;
				geom.geometry.triangles.vertex_count = p_rt_data.vertex_count;
				geom.geometry.triangles.vertex_format = p_rt_data.position_compressed ? RD::DATA_FORMAT_R16G16B16A16_UNORM : RD::DATA_FORMAT_R32G32B32_SFLOAT;
				if (p_rt_data.index_buffer.is_valid()) {
					geom.geometry.triangles.index_buffer = p_rt_data.index_buffer;
					geom.geometry.triangles.index_offset = 0;
					geom.geometry.triangles.index_count = p_rt_data.index_count;
				}
				RD::AccelerationStructureGeometry geoms[1] = { geom };
				slot.blas[next_idx] = rd->blas_create(Span<RD::AccelerationStructureGeometry>(geoms, 1), RD::ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT);
				if (!slot.blas[next_idx].is_valid()) {
					return RID();
				}
			}
			Error err = rd->blas_build(slot.blas[next_idx]);
			if (err != OK) {
				return RID();
			}
			slot.active_blas = next_idx;
			slot.built_deform_version = p_rt_data.deform_version;
		}
		return slot.blas[slot.active_blas];
	}

	for (uint32_t k = 0; k < DYNAMIC_BLAS_RING_SLOTS; k++) {
		if (slot.blas[k].is_valid() && rd->acceleration_structure_is_valid(slot.blas[k])) {
			rd->free_rid(slot.blas[k]);
		}
	}
	slot = DynamicSurfaceBLASEntry::BufferSlot();

	RD::AccelerationStructureGeometry geom;
	geom.flags = RD::ACCELERATION_STRUCTURE_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT;
	geom.geometry.triangles.vertex_buffer = p_rt_data.vertex_buffer;
	geom.geometry.triangles.vertex_offset = 0;
	geom.geometry.triangles.vertex_stride = p_rt_data.position_stride;
	geom.geometry.triangles.vertex_count = p_rt_data.vertex_count;
	geom.geometry.triangles.vertex_format = p_rt_data.position_compressed ? RD::DATA_FORMAT_R16G16B16A16_UNORM : RD::DATA_FORMAT_R32G32B32_SFLOAT;
	if (p_rt_data.index_buffer.is_valid()) {
		geom.geometry.triangles.index_buffer = p_rt_data.index_buffer;
		geom.geometry.triangles.index_offset = 0;
		geom.geometry.triangles.index_count = p_rt_data.index_count;
	}

	RD::AccelerationStructureGeometry geoms[1] = { geom };
	RID blas = rd->blas_create(Span<RD::AccelerationStructureGeometry>(geoms, 1), RD::ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT);
	if (!blas.is_valid()) {
		return RID();
	}

	Error err = rd->blas_build(blas);
	if (err != OK) {
		rd->free_rid(blas);
		return RID();
	}

	slot.blas[0] = blas;
	slot.active_blas = 0;
	slot.vertex_buffer = p_rt_data.vertex_buffer;
	slot.index_buffer = p_rt_data.index_buffer;
	slot.vertex_count = p_rt_data.vertex_count;
	slot.index_count = p_rt_data.index_count;
	slot.lod_index = p_rt_data.lod_index;
	slot.format = p_rt_data.format;
	slot.built_deform_version = p_rt_data.deform_version;
	return blas;
}

void HWRTScene::_prune_caches() {
	RD *rd = RD::get_singleton();
	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	MaterialStorage *material_storage = MaterialStorage::get_singleton();

	if (!dynamic_blas_cache.is_empty()) {
		constexpr uint64_t IDLE_EVICT_FRAMES = 120;

		LocalVector<RID> to_erase;
		for (const KeyValue<RID, CachedDynamicMeshInstance> &E : dynamic_blas_cache) {
			bool owned = mesh_storage && mesh_storage->owns_mesh_instance(E.key);
			if (!owned) {
				// MeshInstance was freed: MeshStorage already freed its vertex_buffers, which auto-freed dependent BLASes in RD.
				to_erase.push_back(E.key);
			} else if (frame_counter - E.value.last_used_frame > IDLE_EVICT_FRAMES) {
				if (rd) {
					for (const KeyValue<uint64_t, DynamicSurfaceBLASEntry> &S : E.value.surfaces) {
						for (uint32_t b = 0; b < 2; b++) {
							const DynamicSurfaceBLASEntry::BufferSlot &slot = S.value.slots[b];
							for (uint32_t k = 0; k < DYNAMIC_BLAS_RING_SLOTS; k++) {
								if (slot.blas[k].is_valid() && rd->acceleration_structure_is_valid(slot.blas[k])) {
									rd->free_rid(slot.blas[k]);
								}
							}
						}
					}
				}
				to_erase.push_back(E.key);
			}
		}

		for (const RID &rid : to_erase) {
			dynamic_blas_cache.erase(rid);
		}
	}

	// Prune freed materials from material_cache so stale RIDs cannot linger or collide after reuse.
	if (!material_cache.is_empty() && material_storage) {
		LocalVector<RID> dead_mats;
		for (const KeyValue<RID, CachedMaterial> &E : material_cache) {
			if (!material_storage->owns_material(E.key)) {
				dead_mats.push_back(E.key);
			}
		}
		for (const RID &rid : dead_mats) {
			material_cache.erase(rid);
		}
	}
}

int32_t HWRTScene::_register_frame_texture(RID p_rd_texture) {
	if (!p_rd_texture.is_valid()) {
		return -1;
	}
	int32_t *existing = persistent_texture_map.getptr(p_rd_texture);
	if (existing) {
		bindless_texture_last_used[*existing] = frame_counter;
		return *existing;
	}
	RD *rd = RD::get_singleton();
	if (!rd->texture_is_valid(p_rd_texture) || rd->texture_get_format(p_rd_texture).texture_type != RD::TEXTURE_TYPE_2D) {
		return -1;
	}

	// Find a free slot or evict the least-recently-used slot from an earlier frame (never evict a current-frame slot).
	int32_t chosen_slot = -1;
	uint64_t oldest_frame = UINT64_MAX;
	for (uint32_t i = 0; i < MAX_BINDLESS_TEXTURES; i++) {
		uint64_t last_used = bindless_texture_last_used[i];
		if (last_used == 0) {
			chosen_slot = int32_t(i);
			break;
		}
		if (last_used < frame_counter && last_used < oldest_frame) {
			oldest_frame = last_used;
			chosen_slot = int32_t(i);
		}
	}
	if (chosen_slot < 0) {
		return -1;
	}

	if (bindless_texture_last_used[chosen_slot] != 0) {
		persistent_texture_map.erase(bindless_textures[chosen_slot]);
	}
	bindless_textures.write[chosen_slot] = p_rd_texture;
	bindless_texture_last_used[chosen_slot] = frame_counter;
	persistent_texture_map.insert(p_rd_texture, chosen_slot);
	texture_table_epoch++;
	return chosen_slot;
}

uint32_t HWRTScene::_register_frame_material(RID p_material, MaterialStorage::MaterialRTData &r_rt_data) {
	MaterialStorage *material_storage = MaterialStorage::get_singleton();

	uint32_t *existing_idx = frame_material_map.getptr(p_material);
	if (existing_idx) {
		CachedMaterial *cached = material_cache.getptr(p_material);
		if (cached) {
			r_rt_data = cached->data;
		} else {
			r_rt_data = MaterialStorage::MaterialRTData();
		}
		return *existing_idx;
	}

	r_rt_data = MaterialStorage::MaterialRTData();
	if (p_material.is_valid() && material_storage->owns_material(p_material)) {
		uint64_t version = material_storage->material_get_rt_version(p_material);
		CachedMaterial *cached = material_cache.getptr(p_material);
		if (cached && cached->rt_version == version) {
			r_rt_data = cached->data;
		} else {
			material_storage->material_get_rt_data(p_material, r_rt_data);
			CachedMaterial entry;
			entry.rt_version = version;
			entry.data = r_rt_data;
			material_cache[p_material] = entry;
		}
	}

	HWRTMaterialDataGPU gpu_mat;
	gpu_mat.albedo_color[0] = r_rt_data.albedo_color.r;
	gpu_mat.albedo_color[1] = r_rt_data.albedo_color.g;
	gpu_mat.albedo_color[2] = r_rt_data.albedo_color.b;
	gpu_mat.albedo_color[3] = r_rt_data.albedo_color.a;

	gpu_mat.emission_roughness[0] = r_rt_data.emission_color.r;
	gpu_mat.emission_roughness[1] = r_rt_data.emission_color.g;
	gpu_mat.emission_roughness[2] = r_rt_data.emission_color.b;
	gpu_mat.emission_roughness[3] = r_rt_data.roughness;

	gpu_mat.uv1_scale_metallic[0] = r_rt_data.uv1_scale.x;
	gpu_mat.uv1_scale_metallic[1] = r_rt_data.uv1_scale.y;
	gpu_mat.uv1_scale_metallic[2] = r_rt_data.uv1_scale.z;
	gpu_mat.uv1_scale_metallic[3] = r_rt_data.metallic;

	gpu_mat.uv1_offset_trans[0] = r_rt_data.uv1_offset.x;
	gpu_mat.uv1_offset_trans[1] = r_rt_data.uv1_offset.y;
	gpu_mat.uv1_offset_trans[2] = r_rt_data.uv1_offset.z;
	gpu_mat.uv1_offset_trans[3] = r_rt_data.shadow_transmittance;

	gpu_mat.albedo_tex_index = _register_frame_texture(r_rt_data.albedo_texture_rd);
	gpu_mat.roughness_tex_index = _register_frame_texture(r_rt_data.roughness_texture_rd);
	gpu_mat.emission_tex_index = _register_frame_texture(r_rt_data.emission_texture_rd);
	gpu_mat.metallic_tex_index = _register_frame_texture(r_rt_data.metallic_texture_rd);
	gpu_mat.texture_channels = (uint32_t(r_rt_data.roughness_texture_channel) & 7u) | ((uint32_t(r_rt_data.metallic_texture_channel) & 7u) << 3u);
	// If a material drives metallic from an ORM/metallic texture (glTF sets scalar metallic=1.0)
	// and the bindless texture table is saturated, safely fall back to dielectric (0.0) instead of solid metal.
	if (r_rt_data.metallic_texture_rd.is_valid() && gpu_mat.metallic_tex_index < 0) {
		gpu_mat.uv1_scale_metallic[3] = 0.0f;
	}

	uint32_t flags = 0;
	if (r_rt_data.is_transparent) {
		flags |= MAT_FLAG_TRANSPARENT;
	}
	if (r_rt_data.is_alpha_scissor) {
		flags |= MAT_FLAG_ALPHA_SCISSOR;
	}
	if (r_rt_data.is_double_sided) {
		flags |= MAT_FLAG_DOUBLE_SIDED;
	}
	if (r_rt_data.albedo_from_vertex_color) {
		flags |= MAT_FLAG_ALBEDO_FROM_VCOLOR;
	}
	if (r_rt_data.vertex_color_is_srgb) {
		flags |= MAT_FLAG_VCOLOR_SRGB;
	}
	if (r_rt_data.emission_multiply) {
		flags |= MAT_FLAG_EMISSION_MULTIPLY;
	}
	gpu_mat.flags = flags;
	gpu_mat.alpha_scissor_threshold = r_rt_data.alpha_scissor_threshold;
	gpu_mat.emission_energy = r_rt_data.emission_color.a;

	uint32_t mat_idx = gpu_materials.size();
	gpu_materials.push_back(gpu_mat);
	frame_material_map.insert(p_material, mat_idx);
	return mat_idx;
}

void HWRTScene::_ensure_tlas_capacity(FrameRingSlot &r_slot, uint32_t p_count) {
	uint32_t needed = MAX(p_count, 64u);
	if (r_slot.tlas.is_valid() && r_slot.tlas_capacity >= needed) {
		return;
	}
	if (r_slot.tlas.is_valid()) {
		RD::get_singleton()->free_rid(r_slot.tlas);
		r_slot.tlas = RID();
		r_slot.uniform_sets.clear();
	}
	uint32_t new_cap = MAX(256u, r_slot.tlas_capacity ? r_slot.tlas_capacity * 2u : 256u);
	while (new_cap < needed) {
		new_cap *= 2u;
	}
	r_slot.tlas = RD::get_singleton()->tlas_create(new_cap, RD::ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT);
	r_slot.tlas_capacity = r_slot.tlas.is_valid() ? new_cap : 0;
}

void HWRTScene::_ensure_instance_buffer_capacity(FrameRingSlot &r_slot, uint32_t p_count) {
	uint32_t needed = MAX(p_count, 1u);
	if (r_slot.instance_buffer.is_valid() && r_slot.instance_buffer_capacity >= needed) {
		return;
	}
	if (r_slot.instance_buffer.is_valid()) {
		RD::get_singleton()->free_rid(r_slot.instance_buffer);
		r_slot.instance_buffer = RID();
		r_slot.uniform_sets.clear();
	}
	uint32_t new_cap = MAX(256u, r_slot.instance_buffer_capacity ? r_slot.instance_buffer_capacity * 2u : 256u);
	while (new_cap < needed) {
		new_cap *= 2u;
	}
	r_slot.instance_buffer = RD::get_singleton()->storage_buffer_create(new_cap * sizeof(HWRTInstanceDataGPU));
	r_slot.instance_buffer_capacity = r_slot.instance_buffer.is_valid() ? new_cap : 0;
}

void HWRTScene::_ensure_material_buffer_capacity(FrameRingSlot &r_slot, uint32_t p_count) {
	uint32_t needed = MAX(p_count, 1u);
	if (r_slot.material_buffer.is_valid() && r_slot.material_buffer_capacity >= needed) {
		return;
	}
	if (r_slot.material_buffer.is_valid()) {
		RD::get_singleton()->free_rid(r_slot.material_buffer);
		r_slot.material_buffer = RID();
		r_slot.uniform_sets.clear();
	}
	uint32_t new_cap = MAX(128u, r_slot.material_buffer_capacity ? r_slot.material_buffer_capacity * 2u : 128u);
	while (new_cap < needed) {
		new_cap *= 2u;
	}
	r_slot.material_buffer = RD::get_singleton()->storage_buffer_create(new_cap * sizeof(HWRTMaterialDataGPU));
	r_slot.material_buffer_capacity = r_slot.material_buffer.is_valid() ? new_cap : 0;
}

void HWRTScene::update(const RenderDataRD *p_render_data, bool p_include_translucent_from_visible, bool p_include_reflections, bool p_include_ao) {
	tlas_valid = false;
	if (!is_supported() || !p_render_data) {
		return;
	}

	RD *rd = RD::get_singleton();
	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	frame_counter++;

	RID default_white = texture_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	if (bindless_textures.size() != int(MAX_BINDLESS_TEXTURES)) {
		bindless_textures.resize(MAX_BINDLESS_TEXTURES);
		for (uint32_t i = 0; i < MAX_BINDLESS_TEXTURES; i++) {
			bindless_textures.write[i] = default_white;
			bindless_texture_last_used[i] = 0;
		}
		persistent_texture_map.clear();
		texture_table_epoch++;
	}

	// Invalidate cached MaterialRTData and persistent texture slots if any texture was replaced (e.g. texture streaming or hot reload).
	const uint64_t current_tex_epoch = texture_storage->get_rt_texture_replace_epoch();
	if (cached_texture_replace_epoch != current_tex_epoch) {
		material_cache.clear();
		persistent_texture_map.clear();
		for (uint32_t i = 0; i < MAX_BINDLESS_TEXTURES; i++) {
			bindless_textures.write[i] = default_white;
			bindless_texture_last_used[i] = 0;
		}
		texture_table_epoch++;
		cached_texture_replace_epoch = current_tex_epoch;
	} else if (!persistent_texture_map.is_empty()) {
		// Evict any texture RID that was freed since the last frame so uniform_set_create never sees a dead RID.
		LocalVector<RID> dead_textures;
		for (const KeyValue<RID, int32_t> &E : persistent_texture_map) {
			if (!rd->texture_is_valid(E.key)) {
				dead_textures.push_back(E.key);
			}
		}
		if (!dead_textures.is_empty()) {
			for (const RID &dead : dead_textures) {
				int32_t *slot = persistent_texture_map.getptr(dead);
				if (slot) {
					bindless_textures.write[*slot] = default_white;
					bindless_texture_last_used[*slot] = 0;
					persistent_texture_map.erase(dead);
				}
			}
			texture_table_epoch++;
		}
	}

	// Advance ring slot so multiple Editor viewports or in-flight GPU frames never clobber each other's TLAS/SSBOs.
	current_ring_slot = (current_ring_slot + 1u) % FRAME_RING_SLOTS;
	FrameRingSlot &ring = ring_slots[current_ring_slot];

	const int lod_mode = CLAMP(GLOBAL_GET_CACHED(int, "rendering/raytracing/scene/lod_simplification"), 0, 3);
	const float proxy_lod_bias = CLAMP(GLOBAL_GET_CACHED(float, "rendering/raytracing/scene/proxy_lod_bias"), 0.0f, 1.0f);
	const float shadow_lod0_distance = CLAMP(GLOBAL_GET_CACHED(float, "rendering/raytracing/scene/shadow_lod0_distance"), 0.0f, 200.0f);
	const float min_proxy_size = CLAMP(GLOBAL_GET_CACHED(float, "rendering/raytracing/scene/min_proxy_size"), 0.0f, 5.0f);
	const float max_dynamic_mesh_distance = CLAMP(GLOBAL_GET_CACHED(float, "rendering/raytracing/scene/max_dynamic_mesh_distance"), 0.0f, 200.0f);
	const uint32_t max_tlas_instances = (uint32_t)CLAMP(GLOBAL_GET_CACHED(int, "rendering/raytracing/scene/max_instances"), 256, 131072);
	const uint32_t max_multimesh_instances = (uint32_t)CLAMP(GLOBAL_GET_CACHED(int, "rendering/raytracing/shadows/max_multimesh_instances"), 64, 65536);
	const float refl_max_distance = MAX(
			CLAMP(GLOBAL_GET_CACHED(float, "rendering/raytracing/reflections/max_distance"), 5.0f, 500.0f),
			GLOBAL_GET_CACHED(bool, "rendering/raytracing/gi/enabled") ? CLAMP(GLOBAL_GET_CACHED(float, "rendering/raytracing/gi/max_distance"), 5.0f, 200.0f) : 0.0f);
	const Vector3 cam_pos = p_render_data->scene_data ? p_render_data->scene_data->cam_transform.origin : Vector3();

	last_stats = SceneStats();

	tlas_instances.clear();
	gpu_instances.clear();
	gpu_materials.clear();
	frame_material_map.clear();

	auto build_base_gpu_instance = [&](const MeshStorage::MeshSurfaceRTData &surf_rt, uint32_t mat_idx) -> HWRTInstanceDataGPU {
		HWRTInstanceDataGPU gpu_inst;
		gpu_inst.vertex_address = rd->buffer_get_device_address(surf_rt.vertex_buffer);
		gpu_inst.attribute_address = surf_rt.attribute_buffer.is_valid() ? rd->buffer_get_device_address(surf_rt.attribute_buffer) : 0;
		gpu_inst.index_address = surf_rt.index_buffer.is_valid() ? rd->buffer_get_device_address(surf_rt.index_buffer) : 0;
		gpu_inst.material_index = mat_idx;

		uint32_t gflags = 0;
		if (surf_rt.index_buffer.is_valid()) {
			gflags |= GEOM_FLAG_HAS_INDEX;
			if (surf_rt.index_is_16bit) {
				gflags |= GEOM_FLAG_INDEX_16BIT;
			}
		}
		if (surf_rt.compressed) {
			gflags |= GEOM_FLAG_COMPRESSED;
		}
		if (surf_rt.position_compressed) {
			gflags |= GEOM_FLAG_POS_COMPRESSED;
		}
		if (surf_rt.uv_offset != UINT32_MAX && surf_rt.attribute_buffer.is_valid()) {
			gflags |= GEOM_FLAG_HAS_UV;
		}
		if (surf_rt.color_offset != UINT32_MAX && surf_rt.attribute_buffer.is_valid()) {
			gflags |= GEOM_FLAG_HAS_COLOR;
		}
		if (surf_rt.lod_index > 0) {
			gflags |= GEOM_FLAG_PROXY_LOD;
		}
		if (surf_rt.is_deformed) {
			gflags |= GEOM_FLAG_DYNAMIC_DEFORM;
		}
		gpu_inst.geometry_flags = gflags;
		gpu_inst.vertex_stride = surf_rt.position_stride;
		gpu_inst.attribute_stride = surf_rt.attribute_stride;
		gpu_inst.uv_offset = surf_rt.uv_offset != UINT32_MAX ? surf_rt.uv_offset : 0;
		gpu_inst.color_offset = surf_rt.color_offset != UINT32_MAX ? surf_rt.color_offset : 0;
		gpu_inst.uv_scale[0] = surf_rt.uv_scale.x;
		gpu_inst.uv_scale[1] = surf_rt.uv_scale.y;
		gpu_inst.uv_scale[2] = surf_rt.uv_scale.z;
		gpu_inst.uv_scale[3] = surf_rt.uv_scale.w;
		return gpu_inst;
	};

	auto build_tlas_instance_flags = [](const MaterialStorage::MaterialRTData &mat_rt, bool cast_double_sided) -> BitField<RD::AccelerationStructureInstanceFlagBits> {
		BitField<RD::AccelerationStructureInstanceFlagBits> inst_flags = 0;
		if (mat_rt.is_transparent || mat_rt.is_alpha_scissor) {
			inst_flags.set_flag(RD::ACCELERATION_STRUCTURE_INSTANCE_FORCE_NO_OPAQUE_BIT);
		} else {
			inst_flags.set_flag(RD::ACCELERATION_STRUCTURE_INSTANCE_FORCE_OPAQUE_BIT);
		}
		// Disable triangle face culling for double-sided materials, cast_double_sided_shadows, and thin transparent panes.
		if (mat_rt.is_double_sided || cast_double_sided || mat_rt.is_transparent) {
			inst_flags.set_flag(RD::ACCELERATION_STRUCTURE_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT);
		}
		return inst_flags;
	};

	auto dist_to_aabb = [&](const AABB &p_aabb) -> float {
		Vector3 closest = cam_pos.clamp(p_aabb.position, p_aabb.position + p_aabb.size);
		return closest.distance_to(cam_pos);
	};

	auto push_tlas_instance_prebuilt = [&](const HWRTInstanceDataGPU &p_base_gpu_inst, const MeshStorage::MeshSurfaceRTData &p_surf_rt, RID p_blas, const Transform3D &p_world_xform, const Transform3D &p_aabb_xform, BitField<RD::AccelerationStructureInstanceFlagBits> p_flags, uint8_t p_mask, const Color *p_inst_color = nullptr) -> bool {
		if (tlas_instances.size() >= max_tlas_instances || gpu_instances.size() >= (1u << 24)) {
			return false;
		}
		uint32_t inst_idx = gpu_instances.size();
		HWRTInstanceDataGPU gpu_inst = p_base_gpu_inst;
		if (p_inst_color != nullptr) {
			gpu_inst.instance_color[0] = p_inst_color->r;
			gpu_inst.instance_color[1] = p_inst_color->g;
			gpu_inst.instance_color[2] = p_inst_color->b;
			gpu_inst.instance_color[3] = p_inst_color->a;
		}
		gpu_instances.push_back(gpu_inst);

		RD::AccelerationStructureInstance tlas_inst;
		tlas_inst.transform = p_surf_rt.position_compressed ? (p_world_xform * p_aabb_xform) : p_world_xform;
		tlas_inst.id = inst_idx;
		tlas_inst.hit_sbt_range = 0;
		tlas_inst.blas = p_blas;
		tlas_inst.flags = p_flags;
		tlas_inst.mask = p_mask;
		tlas_instances.push_back(tlas_inst);

		const uint32_t actual_tris = p_surf_rt.index_buffer.is_valid() ? (p_surf_rt.index_count / 3u) : (p_surf_rt.vertex_count / 3u);
		const uint32_t lod0_tris = p_surf_rt.index_buffer.is_valid() ? (p_surf_rt.lod0_index_count / 3u) : (p_surf_rt.vertex_count / 3u);
		last_stats.actual_triangles += actual_tris;
		last_stats.lod0_triangles += lod0_tris;
		if (p_surf_rt.lod_index > 0) {
			last_stats.proxy_lod_instances++;
		}
		return true;
	};

	auto push_tlas_instance = [&](const MeshStorage::MeshSurfaceRTData &p_surf_rt, RID p_blas, const Transform3D &p_world_xform, uint32_t p_mat_idx, BitField<RD::AccelerationStructureInstanceFlagBits> p_flags, uint8_t p_mask, const Color *p_inst_color = nullptr) -> bool {
		if (tlas_instances.size() >= max_tlas_instances || gpu_instances.size() >= (1u << 24)) {
			return false;
		}
		HWRTInstanceDataGPU gpu_inst = build_base_gpu_instance(p_surf_rt, p_mat_idx);
		Transform3D aabb_xform = p_surf_rt.position_compressed ? Transform3D(Basis::from_scale(p_surf_rt.aabb.size), p_surf_rt.aabb.position) : Transform3D();
		return push_tlas_instance_prebuilt(gpu_inst, p_surf_rt, p_blas, p_world_xform, aabb_xform, p_flags, p_mask, p_inst_color);
	};

	auto resolve_mesh_surface_blas = [&](RID p_mesh_instance, RID p_mesh, uint32_t p_surface_index, MeshStorage::MeshSurfaceRTData &r_surf_rt, float p_lod_bias, bool p_allow_dynamic_deform) -> RID {
		if (!mesh_storage->mesh_instance_get_surface_rt_data(p_mesh_instance, p_mesh, p_surface_index, r_surf_rt, p_lod_bias)) {
			return RID();
		}
		if (r_surf_rt.is_deformed) {
			bool frozen_reuse = false;
			RID blas = _get_or_build_dynamic_surface_blas(p_mesh_instance, p_surface_index, r_surf_rt, p_allow_dynamic_deform, frozen_reuse);
			if (blas.is_valid()) {
				if (frozen_reuse) {
					last_stats.frozen_dynamic_instances++;
				}
				return blas;
			}
			// Beyond max_dynamic_mesh_distance with no cached dynamic BLAS yet: fall back to static base/proxy mesh BLAS.
			if (!p_allow_dynamic_deform) {
				last_stats.frozen_dynamic_instances++;
				if (!mesh_storage->mesh_get_surface_rt_data(p_mesh, p_surface_index, r_surf_rt, p_lod_bias)) {
					return RID();
				}
				return _get_or_build_surface_blas(p_mesh, p_surface_index, r_surf_rt);
			}
			return RID();
		}
		return _get_or_build_surface_blas(p_mesh, p_surface_index, r_surf_rt);
	};

	// Deduplicate geometry instances across all shadow passes, stationary positional-light volumes, and visible instances.
	HashSet<const RenderGeometryInstance *> seen_instances;

	auto add_geometry_instance = [&](const RenderGeometryInstance *p_gi) {
		if (tlas_instances.size() >= max_tlas_instances) {
			return;
		}
		const RenderGeometryInstanceBase *ginst = static_cast<const RenderGeometryInstanceBase *>(p_gi);
		if (!ginst || !ginst->data) {
			return;
		}
		const bool instance_casts_shadows = ginst->data->cast_shadows;
		if (!instance_casts_shadows && !p_include_reflections && !p_include_ao) {
			return;
		}

		auto compute_surface_masks = [&](const MaterialStorage::MaterialRTData &mat_rt, bool p_allow_refl_proxy, uint8_t &r_shadow_mask, uint8_t &r_refl_mask, uint8_t &r_ao_mask) {
			r_shadow_mask = 0;
			r_refl_mask = 0;
			r_ao_mask = 0;
			if (instance_casts_shadows) {
				if (mat_rt.is_transparent) {
					if (p_include_translucent_from_visible) {
						r_shadow_mask |= MASK_TRANSLUCENT_SHADOW;
					}
				} else if (mat_rt.casts_shadows) {
					r_shadow_mask |= MASK_OPAQUE_SHADOW;
				}
			}
			if (p_include_reflections && p_allow_refl_proxy) {
				r_refl_mask |= mat_rt.is_transparent ? MASK_TRANSLUCENT_REFLECTION : MASK_OPAQUE_REFLECTION;
			}
			if (p_include_ao && !mat_rt.is_transparent) {
				r_ao_mask |= MASK_OPAQUE_AO;
			}
		};

		if (ginst->data->base_type == RSE::INSTANCE_MESH) {
			RID mesh_rid = ginst->data->base;
			if (!mesh_rid.is_valid() || !mesh_storage->owns_mesh(mesh_rid)) {
				return;
			}

			const float inst_dist = dist_to_aabb(ginst->transformed_aabb);
			const float aabb_diag = ginst->transformed_aabb.size.length();
			const bool allow_refl_proxy = (min_proxy_size <= 0.0f) || (aabb_diag >= min_proxy_size);
			if (!instance_casts_shadows && !p_include_ao && !allow_refl_proxy) {
				last_stats.culled_small_instances++;
				return;
			}
			if (!instance_casts_shadows && !p_include_ao && p_include_reflections && inst_dist > refl_max_distance) {
				last_stats.culled_distance_instances++;
				return;
			}

			const bool allow_dynamic_deform = (max_dynamic_mesh_distance > 0.0f) && (inst_dist <= max_dynamic_mesh_distance);
			const bool want_proxy_refl = (lod_mode != LOD_SIMPLIFY_OFF);
			const bool want_proxy_shadow = (lod_mode == LOD_SIMPLIFY_ALL) ||
					(lod_mode == LOD_SIMPLIFY_REFLECTIONS_GI_DISTANT_SHADOWS && inst_dist > shadow_lod0_distance);

			uint32_t surface_count = 0;
			const RID *mesh_materials = mesh_storage->mesh_get_surface_count_and_materials(mesh_rid, surface_count);
			if (!mesh_materials || surface_count == 0) {
				return;
			}

			const RID *inst_materials = ginst->data->surface_materials.ptr();
			const uint32_t inst_mat_count = ginst->data->surface_materials.size();

			for (uint32_t s = 0; s < surface_count; s++) {
				if (tlas_instances.size() >= max_tlas_instances) {
					break;
				}

				RID mat_rid = ginst->data->material_override.is_valid()
						? ginst->data->material_override
						: ((s < inst_mat_count && inst_materials[s].is_valid()) ? inst_materials[s] : mesh_materials[s]);

				MaterialStorage::MaterialRTData mat_rt;
				uint32_t mat_idx = _register_frame_material(mat_rid, mat_rt);

				uint8_t shadow_mask = 0;
				uint8_t refl_mask = 0;
				uint8_t ao_mask = 0;
				compute_surface_masks(mat_rt, allow_refl_proxy, shadow_mask, refl_mask, ao_mask);
				const uint8_t lod0_mask = shadow_mask | ao_mask;
				const uint8_t full_mask = lod0_mask | refl_mask;
				if (full_mask == 0) {
					if (p_include_reflections && !allow_refl_proxy) {
						last_stats.culled_small_instances++;
					}
					continue;
				}

				const BitField<RD::AccelerationStructureInstanceFlagBits> inst_flags = build_tlas_instance_flags(mat_rt, ginst->data->cast_double_sided_shadows);

				if (want_proxy_refl) {
					MeshStorage::MeshSurfaceRTData proxy_rt;
					RID proxy_blas = resolve_mesh_surface_blas(ginst->mesh_instance, mesh_rid, s, proxy_rt, proxy_lod_bias, allow_dynamic_deform);
					if (!proxy_blas.is_valid()) {
						continue;
					}

					if (proxy_rt.lod_index == 0 || lod0_mask == 0 || want_proxy_shadow) {
						// Single TLAS instance covers shadows, AO, and reflections/GI.
						push_tlas_instance(proxy_rt, proxy_blas, ginst->transform, mat_idx, inst_flags, full_mask);
					} else {
						// Keep exact LOD 0 for nearby RT shadows & RTAO (prevents curved-surface proxy self-occlusion) and Proxy LOD for RT reflections.
						MeshStorage::MeshSurfaceRTData lod0_rt;
						RID lod0_blas = resolve_mesh_surface_blas(ginst->mesh_instance, mesh_rid, s, lod0_rt, -1.0f, allow_dynamic_deform);
						if (lod0_blas.is_valid()) {
							push_tlas_instance(lod0_rt, lod0_blas, ginst->transform, mat_idx, inst_flags, lod0_mask);
						}
						if (refl_mask != 0) {
							push_tlas_instance(proxy_rt, proxy_blas, ginst->transform, mat_idx, inst_flags, refl_mask);
						}
					}
				} else {
					MeshStorage::MeshSurfaceRTData lod0_rt;
					RID lod0_blas = resolve_mesh_surface_blas(ginst->mesh_instance, mesh_rid, s, lod0_rt, -1.0f, allow_dynamic_deform);
					if (!lod0_blas.is_valid()) {
						continue;
					}
					push_tlas_instance(lod0_rt, lod0_blas, ginst->transform, mat_idx, inst_flags, full_mask);
				}
			}
		} else if (ginst->data->base_type == RSE::INSTANCE_MULTIMESH) {
			RID mm_rid = ginst->data->base;
			if (!mm_rid.is_valid() || !mesh_storage->owns_multimesh(mm_rid)) {
				return;
			}

			MeshStorage::MultiMeshRTData mm_rt;
			if (!mesh_storage->multimesh_get_rt_data(mm_rid, mm_rt)) {
				return;
			}

			RID mesh_rid = mm_rt.mesh;
			if (!mesh_rid.is_valid() || !mesh_storage->owns_mesh(mesh_rid)) {
				return;
			}

			uint32_t surface_count = 0;
			const RID *mesh_materials = mesh_storage->mesh_get_surface_count_and_materials(mesh_rid, surface_count);
			if (!mesh_materials || surface_count == 0) {
				return;
			}

			const uint32_t count = MIN(mm_rt.instance_count, max_multimesh_instances);
			if (count == 0) {
				return;
			}

			const bool want_proxy_refl = (lod_mode != LOD_SIMPLIFY_OFF);

			for (uint32_t s = 0; s < surface_count; s++) {
				if (tlas_instances.size() >= max_tlas_instances) {
					break;
				}

				RID mat_rid = ginst->data->material_override.is_valid()
						? ginst->data->material_override
						: mesh_materials[s];

				MaterialStorage::MaterialRTData mat_rt;
				uint32_t mat_idx = _register_frame_material(mat_rid, mat_rt);

				uint8_t base_shadow_mask = 0;
				uint8_t base_refl_mask = 0;
				uint8_t base_ao_mask = 0;
				compute_surface_masks(mat_rt, true, base_shadow_mask, base_refl_mask, base_ao_mask);
				if ((base_shadow_mask | base_refl_mask | base_ao_mask) == 0) {
					continue;
				}

				MeshStorage::MeshSurfaceRTData lod0_rt;
				if (!mesh_storage->mesh_get_surface_rt_data(mesh_rid, s, lod0_rt, -1.0f)) {
					continue;
				}

				MeshStorage::MeshSurfaceRTData proxy_rt = lod0_rt;
				bool has_proxy_lod = false;
				if (want_proxy_refl && mesh_storage->mesh_get_surface_rt_data(mesh_rid, s, proxy_rt, proxy_lod_bias) && proxy_rt.lod_index > 0) {
					has_proxy_lod = true;
				}

				RID lod0_blas;
				RID proxy_blas;
				if (has_proxy_lod) {
					proxy_blas = _get_or_build_surface_blas(mesh_rid, s, proxy_rt);
					if (!proxy_blas.is_valid()) {
						continue;
					}
					if ((base_shadow_mask | base_ao_mask) != 0 && lod_mode != LOD_SIMPLIFY_ALL) {
						lod0_blas = _get_or_build_surface_blas(mesh_rid, s, lod0_rt);
					}
				} else {
					lod0_blas = _get_or_build_surface_blas(mesh_rid, s, lod0_rt);
					if (!lod0_blas.is_valid()) {
						continue;
					}
				}

				const BitField<RD::AccelerationStructureInstanceFlagBits> inst_flags = build_tlas_instance_flags(mat_rt, ginst->data->cast_double_sided_shadows);
				const bool apply_instance_color = mm_rt.uses_colors && mat_rt.albedo_from_vertex_color;
				const float base_diag = lod0_rt.aabb.size.length();
				const Vector3 base_center = lod0_rt.aabb.get_center();
				const Vector3 parent_scale = ginst->transform.basis.get_scale();
				const float parent_max_scale = MAX(Math::abs(parent_scale.x), MAX(Math::abs(parent_scale.y), Math::abs(parent_scale.z)));

				// Hoist BDA lookups and compressed AABB transforms out of the MultiMesh instance loop.
				const HWRTInstanceDataGPU lod0_gpu_base = lod0_blas.is_valid() ? build_base_gpu_instance(lod0_rt, mat_idx) : HWRTInstanceDataGPU();
				const HWRTInstanceDataGPU proxy_gpu_base = (has_proxy_lod && proxy_blas.is_valid()) ? build_base_gpu_instance(proxy_rt, mat_idx) : HWRTInstanceDataGPU();
				const Transform3D lod0_aabb_xform = lod0_rt.position_compressed ? Transform3D(Basis::from_scale(lod0_rt.aabb.size), lod0_rt.aabb.position) : Transform3D();
				const Transform3D proxy_aabb_xform = (has_proxy_lod && proxy_rt.position_compressed) ? Transform3D(Basis::from_scale(proxy_rt.aabb.size), proxy_rt.aabb.position) : Transform3D();

				for (uint32_t i = 0; i < count; i++) {
					if (tlas_instances.size() >= max_tlas_instances) {
						break;
					}

					const float *dataptr = mm_rt.data + i * mm_rt.stride_floats;
					Transform3D mm_xform;
					mm_xform.basis.rows[0][0] = dataptr[0];
					mm_xform.basis.rows[0][1] = dataptr[1];
					mm_xform.basis.rows[0][2] = dataptr[2];
					mm_xform.origin.x = dataptr[3];
					mm_xform.basis.rows[1][0] = dataptr[4];
					mm_xform.basis.rows[1][1] = dataptr[5];
					mm_xform.basis.rows[1][2] = dataptr[6];
					mm_xform.origin.y = dataptr[7];
					mm_xform.basis.rows[2][0] = dataptr[8];
					mm_xform.basis.rows[2][1] = dataptr[9];
					mm_xform.basis.rows[2][2] = dataptr[10];
					mm_xform.origin.z = dataptr[11];

					// Skip uninitialized or zero-scaled hidden MultiMesh slots.
					const float sx2 = mm_xform.basis.get_column(0).length_squared();
					const float sy2 = mm_xform.basis.get_column(1).length_squared();
					const float sz2 = mm_xform.basis.get_column(2).length_squared();
					if (sx2 < 1e-12f && sy2 < 1e-12f && sz2 < 1e-12f) {
						continue;
					}

					const Transform3D world_xform = ginst->transform * mm_xform;
					const float inst_max_scale = Math::sqrt(MAX(sx2, MAX(sy2, sz2))) * parent_max_scale;
					const float approx_diag = base_diag * inst_max_scale;
					const Vector3 world_center = world_xform.xform(base_center);
					const float approx_dist = MAX(0.0f, world_center.distance_to(cam_pos) - approx_diag * 0.5f);

					uint8_t inst_shadow_mask = base_shadow_mask;
					uint8_t inst_refl_mask = base_refl_mask;
					uint8_t inst_ao_mask = base_ao_mask;
					if (inst_refl_mask != 0) {
						if (min_proxy_size > 0.0f && approx_diag < min_proxy_size) {
							inst_refl_mask = 0;
						} else if (approx_dist > refl_max_distance) {
							inst_refl_mask = 0;
						}
					}
					const uint8_t inst_lod0_mask = inst_shadow_mask | inst_ao_mask;
					const uint8_t full_mask = inst_lod0_mask | inst_refl_mask;
					if (full_mask == 0) {
						if (min_proxy_size > 0.0f && approx_diag < min_proxy_size) {
							last_stats.culled_small_instances++;
						} else {
							last_stats.culled_distance_instances++;
						}
						continue;
					}

					Color inst_color(1.0f, 1.0f, 1.0f, 1.0f);
					const Color *color_ptr = nullptr;
					if (apply_instance_color) {
						const float *colorptr = dataptr + mm_rt.color_offset_floats;
						inst_color = Color(colorptr[0], colorptr[1], colorptr[2], colorptr[3]);
						if (mat_rt.vertex_color_is_srgb) {
							inst_color = inst_color.srgb_to_linear();
						}
						color_ptr = &inst_color;
					}

					if (has_proxy_lod) {
						const bool use_proxy_shadow = (lod_mode == LOD_SIMPLIFY_ALL) ||
								(lod_mode == LOD_SIMPLIFY_REFLECTIONS_GI_DISTANT_SHADOWS && approx_dist > shadow_lod0_distance);
						if (inst_lod0_mask == 0 || use_proxy_shadow || !lod0_blas.is_valid()) {
							push_tlas_instance_prebuilt(proxy_gpu_base, proxy_rt, proxy_blas, world_xform, proxy_aabb_xform, inst_flags, full_mask, color_ptr);
						} else {
							push_tlas_instance_prebuilt(lod0_gpu_base, lod0_rt, lod0_blas, world_xform, lod0_aabb_xform, inst_flags, inst_lod0_mask, color_ptr);
							if (inst_refl_mask != 0) {
								push_tlas_instance_prebuilt(proxy_gpu_base, proxy_rt, proxy_blas, world_xform, proxy_aabb_xform, inst_flags, inst_refl_mask, color_ptr);
							}
						}
					} else {
						push_tlas_instance_prebuilt(lod0_gpu_base, lod0_rt, lod0_blas, world_xform, lod0_aabb_xform, inst_flags, full_mask, color_ptr);
					}
				}
			}
		}
	};

	// 1. Collect all shadow-casting instances across active shadow passes (includes off-screen casters).
	for (int i = 0; i < p_render_data->render_shadow_count; i++) {
		const PagedArray<RenderGeometryInstance *> &shadow_instances = p_render_data->render_shadows[i].instances;
		for (uint32_t j = 0; j < shadow_instances.size(); j++) {
			const RenderGeometryInstance *gi = shadow_instances[j];
			if (gi && !seen_instances.has(gi)) {
				seen_instances.insert(gi);
				add_geometry_instance(gi);
			}
		}
	}

	// 2. Collect off-screen shadow casters for stationary positional lights (Omni/Spot/Area) whose shadow maps were cached.
	if (p_render_data->rt_extra_shadow_casters) {
		const LocalVector<RenderGeometryInstance *> &extra_casters = *p_render_data->rt_extra_shadow_casters;
		for (uint32_t i = 0; i < extra_casters.size(); i++) {
			const RenderGeometryInstance *gi = extra_casters[i];
			if (gi && !seen_instances.has(gi)) {
				seen_instances.insert(gi);
				add_geometry_instance(gi);
			}
		}
	}

	// 3. Collect all camera-visible instances (opaque, alpha-scissor, transparent, and non-shadow-casters when reflections are enabled).
	if (p_render_data->instances) {
		const PagedArray<RenderGeometryInstance *> &vis_instances = *p_render_data->instances;
		for (uint32_t i = 0; i < vis_instances.size(); i++) {
			const RenderGeometryInstance *gi = vis_instances[i];
			if (gi && !seen_instances.has(gi)) {
				seen_instances.insert(gi);
				add_geometry_instance(gi);
			}
		}
	}

	// 4. Collect off-screen/behind-camera nearby instances for ray-traced reflections and RTAO.
	if ((p_include_reflections || p_include_ao) && p_render_data->rt_extra_reflection_instances) {
		const LocalVector<RenderGeometryInstance *> &extra_refl = *p_render_data->rt_extra_reflection_instances;
		for (uint32_t i = 0; i < extra_refl.size(); i++) {
			const RenderGeometryInstance *gi = extra_refl[i];
			if (gi && !seen_instances.has(gi)) {
				seen_instances.insert(gi);
				add_geometry_instance(gi);
			}
		}
	}

	// 5. Collect path-tracing scene instances when available (provides off-screen shadow casters
	// for RT volumetric fog when raster shadow passes are skipped in Path Tracing mode).
	if (p_render_data->rt_instances) {
		const PagedArray<RenderGeometryInstance *> &rt_insts = *p_render_data->rt_instances;
		for (uint32_t i = 0; i < rt_insts.size(); i++) {
			const RenderGeometryInstance *gi = rt_insts[i];
			if (gi && !seen_instances.has(gi)) {
				seen_instances.insert(gi);
				add_geometry_instance(gi);
			}
		}
	}

	// Ensure valid GPU buffers even if the scene has zero ray-traceable geometry.
	if (gpu_materials.is_empty()) {
		HWRTMaterialDataGPU dummy_mat;
		gpu_materials.push_back(dummy_mat);
	}
	if (gpu_instances.is_empty()) {
		HWRTInstanceDataGPU dummy_inst;
		gpu_instances.push_back(dummy_inst);
	}

	_ensure_instance_buffer_capacity(ring, gpu_instances.size());
	_ensure_material_buffer_capacity(ring, gpu_materials.size());
	_ensure_tlas_capacity(ring, tlas_instances.size());

	if (!ring.tlas.is_valid() || !ring.instance_buffer.is_valid() || !ring.material_buffer.is_valid()) {
		return;
	}

	rd->buffer_update(ring.instance_buffer, 0, gpu_instances.size() * sizeof(HWRTInstanceDataGPU), gpu_instances.ptr());
	rd->buffer_update(ring.material_buffer, 0, gpu_materials.size() * sizeof(HWRTMaterialDataGPU), gpu_materials.ptr());

	rd->draw_command_begin_label("HWRT Build TLAS");
	Error err = rd->tlas_build(ring.tlas, Span<RD::AccelerationStructureInstance>(tlas_instances.ptr(), tlas_instances.size()));
	rd->draw_command_end_label();

	last_stats.tlas_instances = tlas_instances.size();
	if (frame_counter == 1 || (frame_counter % 60) == 0) {
		print_verbose(vformat("HWRTScene: tlas_inst=%d proxy_lod=%d culled_small=%d culled_dist=%d frozen_dyn=%d tris=%d/%d",
				last_stats.tlas_instances, last_stats.proxy_lod_instances, last_stats.culled_small_instances,
				last_stats.culled_distance_instances, last_stats.frozen_dynamic_instances,
				last_stats.actual_triangles, last_stats.lod0_triangles));
	}

	_prune_caches();

	tlas_valid = (err == OK);
}

RID HWRTScene::get_scene_uniform_set(RID p_shader, uint32_t p_set) const {
	ERR_FAIL_COND_V(!is_valid(), RID());
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, RID());

	const FrameRingSlot &ring = ring_slots[current_ring_slot];
	SceneUniformSetKey key{ p_shader, p_set };
	CachedSceneUniformSet *cached = ring.uniform_sets.getptr(key);
	if (cached &&
			cached->uniform_set.is_valid() &&
			rd->uniform_set_is_valid(cached->uniform_set) &&
			cached->texture_epoch == texture_table_epoch &&
			cached->tlas == ring.tlas &&
			cached->instance_buffer == ring.instance_buffer &&
			cached->material_buffer == ring.material_buffer) {
		return cached->uniform_set;
	}

	if (cached && cached->uniform_set.is_valid() && rd->uniform_set_is_valid(cached->uniform_set)) {
		rd->free_rid(cached->uniform_set);
		cached->uniform_set = RID();
	}

	RID linear_repeat_sampler = MaterialStorage::get_singleton()->sampler_rd_get_default(
			RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR,
			RSE::CANVAS_ITEM_TEXTURE_REPEAT_ENABLED);

	thread_local LocalVector<RD::Uniform> uniforms;
	uniforms.clear();

	{
		RD::Uniform u;
		u.uniform_type = RD::UNIFORM_TYPE_ACCELERATION_STRUCTURE;
		u.binding = 0;
		u.append_id(ring.tlas);
		uniforms.push_back(u);
	}
	{
		RD::Uniform u;
		u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
		u.binding = 1;
		u.append_id(ring.instance_buffer);
		uniforms.push_back(u);
	}
	{
		RD::Uniform u;
		u.uniform_type = RD::UNIFORM_TYPE_STORAGE_BUFFER;
		u.binding = 2;
		u.append_id(ring.material_buffer);
		uniforms.push_back(u);
	}
	{
		RD::Uniform u;
		u.uniform_type = RD::UNIFORM_TYPE_SAMPLER;
		u.binding = 3;
		u.append_id(linear_repeat_sampler);
		uniforms.push_back(u);
	}
	{
		RD::Uniform u(RD::UNIFORM_TYPE_TEXTURE, 4, bindless_textures);
		uniforms.push_back(u);
	}

	RID new_set = rd->uniform_set_create(uniforms, p_shader, p_set);
	if (new_set.is_valid()) {
		CachedSceneUniformSet entry;
		entry.uniform_set = new_set;
		entry.texture_epoch = texture_table_epoch;
		entry.tlas = ring.tlas;
		entry.instance_buffer = ring.instance_buffer;
		entry.material_buffer = ring.material_buffer;
		ring.uniform_sets[key] = entry;
	}
	return new_set;
}

void HWRTScene::_ensure_debug_initialized() {
	if (debug_initialized || !is_supported()) {
		return;
	}
	RD *rd = RD::get_singleton();
	if (!rd) {
		return;
	}

	Vector<String> modes;
	modes.push_back("");
	String defines = "\n#define HWRT_MAX_BINDLESS_TEXTURES " + itos(MAX_BINDLESS_TEXTURES) + "\n";
	debug_shader.initialize(modes, defines);
	debug_shader_version = debug_shader.version_create();
	RID shader_rid = debug_shader.version_get_shader(debug_shader_version, 0);
	if (shader_rid.is_valid()) {
		debug_pipeline = rd->compute_pipeline_create(shader_rid);
	}
	debug_ubo = rd->uniform_buffer_create(sizeof(DebugUBO));
	debug_initialized = debug_pipeline.is_valid() && debug_ubo.is_valid();
}

RID HWRTScene::render_debug(Ref<RenderSceneBuffersRD> p_render_buffers, const Projection &p_projection, const Transform3D &p_cam_transform, uint32_t p_mode, float p_max_distance) {
	if (!is_valid() || p_render_buffers.is_null()) {
		return RID();
	}
	_ensure_debug_initialized();
	if (!debug_initialized) {
		return RID();
	}

	RD *rd = RD::get_singleton();
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	if (!rd || !uniform_set_cache) {
		return RID();
	}

	Size2i size = p_render_buffers->get_internal_size();
	if (size.x <= 0 || size.y <= 0) {
		return RID();
	}

	if (p_render_buffers->has_texture(RB_SCOPE_HWRT_DEBUG, RB_HWRT_DEBUG) && debug_allocated_size != size) {
		p_render_buffers->clear_context(RB_SCOPE_HWRT_DEBUG);
	}
	if (!p_render_buffers->has_texture(RB_SCOPE_HWRT_DEBUG, RB_HWRT_DEBUG)) {
		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
		tf.width = size.x;
		tf.height = size.y;
		tf.array_layers = 1;
		tf.texture_type = RD::TEXTURE_TYPE_2D;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
		p_render_buffers->create_texture_from_format(RB_SCOPE_HWRT_DEBUG, RB_HWRT_DEBUG, tf);
		debug_allocated_size = size;
	}

	RID out_tex = p_render_buffers->get_texture(RB_SCOPE_HWRT_DEBUG, RB_HWRT_DEBUG);
	RID shader_rid = debug_shader.version_get_shader(debug_shader_version, 0);
	RID scene_set = get_scene_uniform_set(shader_rid, 0);
	if (!out_tex.is_valid() || !scene_set.is_valid()) {
		return RID();
	}

	Projection correction;
	correction.set_depth_correction(true);
	Projection inv_proj = (correction * p_projection).inverse();

	DebugUBO ubo = {};
	MaterialStorage::store_camera(inv_proj, ubo.inv_projection);
	MaterialStorage::store_transform(p_cam_transform, ubo.cam_transform);
	ubo.screen_size[0] = size.x;
	ubo.screen_size[1] = size.y;
	ubo.mode = p_mode;
	ubo.flags = 0;
	ubo.max_distance = MAX(p_max_distance, 10.0f);
	rd->buffer_update(debug_ubo, 0, sizeof(DebugUBO), &ubo);

	RD::Uniform u_out(RD::UNIFORM_TYPE_IMAGE, 0, out_tex);
	RD::Uniform u_params(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, debug_ubo);
	RID pass_set = uniform_set_cache->get_cache(shader_rid, 1, u_out, u_params);

	rd->draw_command_begin_label("HWRT Scene Debug View");
	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, debug_pipeline);
	rd->compute_list_bind_uniform_set(cl, scene_set, 0);
	rd->compute_list_bind_uniform_set(cl, pass_set, 1);
	rd->compute_list_dispatch_threads(cl, size.x, size.y, 1);
	rd->compute_list_end();
	rd->draw_command_end_label();

	return out_tex;
}

void HWRTScene::clear() {
	RD *rd = RD::get_singleton();

	if (debug_pipeline.is_valid() && rd) {
		rd->free_rid(debug_pipeline);
		debug_pipeline = RID();
	}
	if (debug_shader_version.is_valid()) {
		debug_shader.version_free(debug_shader_version);
		debug_shader_version = RID();
	}
	if (debug_ubo.is_valid() && rd) {
		rd->free_rid(debug_ubo);
		debug_ubo = RID();
	}
	debug_initialized = false;
	debug_allocated_size = Size2i();

	for (uint32_t s = 0; s < FRAME_RING_SLOTS; s++) {
		FrameRingSlot &ring = ring_slots[s];
		if (rd) {
			for (const KeyValue<SceneUniformSetKey, CachedSceneUniformSet> &E : ring.uniform_sets) {
				if (E.value.uniform_set.is_valid() && rd->uniform_set_is_valid(E.value.uniform_set)) {
					rd->free_rid(E.value.uniform_set);
				}
			}
		}
		ring.uniform_sets.clear();
		if (ring.tlas.is_valid() && rd) {
			rd->free_rid(ring.tlas);
			ring.tlas = RID();
			ring.tlas_capacity = 0;
		}
		if (ring.instance_buffer.is_valid() && rd) {
			rd->free_rid(ring.instance_buffer);
			ring.instance_buffer = RID();
			ring.instance_buffer_capacity = 0;
		}
		if (ring.material_buffer.is_valid() && rd) {
			rd->free_rid(ring.material_buffer);
			ring.material_buffer = RID();
			ring.material_buffer_capacity = 0;
		}
	}
	current_ring_slot = 0;
	tlas_valid = false;
	persistent_texture_map.clear();
	bindless_textures.clear();
	for (uint32_t i = 0; i < MAX_BINDLESS_TEXTURES; i++) {
		bindless_texture_last_used[i] = 0;
	}
	texture_table_epoch++;

	for (KeyValue<RID, CachedMesh *> &E : mesh_blas_cache) {
		CachedMesh *cached = E.value;
		if (cached) {
			if (rd) {
				for (const KeyValue<uint64_t, SurfaceBLASEntry> &S : cached->surfaces) {
					if (S.value.blas.is_valid() && rd->acceleration_structure_is_valid(S.value.blas)) {
						rd->free_rid(S.value.blas);
					}
				}
			}
			memdelete(cached);
		}
	}
	mesh_blas_cache.clear();

	for (const KeyValue<RID, CachedDynamicMeshInstance> &E : dynamic_blas_cache) {
		if (rd) {
			for (const KeyValue<uint64_t, DynamicSurfaceBLASEntry> &S : E.value.surfaces) {
				for (uint32_t b = 0; b < 2; b++) {
					const DynamicSurfaceBLASEntry::BufferSlot &slot = S.value.slots[b];
					for (uint32_t k = 0; k < DYNAMIC_BLAS_RING_SLOTS; k++) {
						if (slot.blas[k].is_valid() && rd->acceleration_structure_is_valid(slot.blas[k])) {
							rd->free_rid(slot.blas[k]);
						}
					}
				}
			}
		}
	}
	dynamic_blas_cache.clear();
	material_cache.clear();
}

HWRTScene::HWRTScene() {
}

HWRTScene::~HWRTScene() {
	clear();
}
