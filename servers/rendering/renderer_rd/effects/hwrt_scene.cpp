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
	return rd->has_feature(RD::SUPPORTS_RAY_QUERY) && rd->has_feature(RD::SUPPORTS_BUFFER_DEVICE_ADDRESS);
}

void HWRTScene::_mesh_dependency_changed(Dependency::DependencyChangedNotification p_notification, DependencyTracker *p_tracker) {
	if (p_notification != Dependency::DEPENDENCY_CHANGED_MESH) {
		return;
	}
	CachedMesh *cached = static_cast<CachedMesh *>(p_tracker->userdata);
	if (!cached || !cached->owner) {
		return;
	}

	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	if (!mesh_storage) {
		cached->surfaces.clear();
		return;
	}

	LocalVector<uint32_t> stale_surfaces;
	for (const KeyValue<uint32_t, SurfaceBLASEntry> &E : cached->surfaces) {
		MeshStorage::MeshSurfaceRTData rt_data;
		if (!mesh_storage->mesh_get_surface_rt_data(cached->mesh_rid, E.key, rt_data) ||
				rt_data.vertex_buffer != E.value.vertex_buffer ||
				rt_data.index_buffer != E.value.index_buffer ||
				rt_data.vertex_count != E.value.vertex_count ||
				rt_data.index_count != E.value.index_count ||
				rt_data.format != E.value.format) {
			// When a surface is cleared/removed, MeshStorage frees vertex_buffer first, which auto-frees
			// the dependent BLAS inside RenderingDevice. Only remove our cache reference here.
			stale_surfaces.push_back(E.key);
		}
	}
	for (uint32_t surf_idx : stale_surfaces) {
		cached->surfaces.erase(surf_idx);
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

	SurfaceBLASEntry *existing = cached->surfaces.getptr(p_surface_index);
	if (existing &&
			existing->vertex_buffer == p_rt_data.vertex_buffer &&
			existing->index_buffer == p_rt_data.index_buffer &&
			existing->vertex_count == p_rt_data.vertex_count &&
			existing->index_count == p_rt_data.index_count &&
			existing->format == p_rt_data.format &&
			existing->blas.is_valid()) {
		return existing->blas;
	}

	RD::AccelerationStructureGeometry geom;
	// Leave OPAQUE_BIT unset at BLAS level and control opaque/non-opaque per TLAS instance via
	// FORCE_OPAQUE / FORCE_NO_OPAQUE so material overrides share the same BLAS.
	geom.flags = RD::ACCELERATION_STRUCTURE_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT;
	geom.vertex_buffer = p_rt_data.vertex_buffer;
	geom.vertex_offset = 0;
	geom.vertex_stride = p_rt_data.position_stride;
	geom.vertex_count = p_rt_data.vertex_count;
	geom.vertex_format = p_rt_data.position_compressed ? RD::DATA_FORMAT_R16G16B16A16_UNORM : RD::DATA_FORMAT_R32G32B32_SFLOAT;
	if (p_rt_data.index_buffer.is_valid()) {
		geom.index_buffer = p_rt_data.index_buffer;
		geom.index_offset = 0;
		geom.index_count = p_rt_data.index_count;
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
	entry.format = p_rt_data.format;
	cached->surfaces[p_surface_index] = entry;

	return blas;
}

RID HWRTScene::_get_or_build_dynamic_surface_blas(RID p_mesh_instance, uint32_t p_surface_index, const MeshStorage::MeshSurfaceRTData &p_rt_data) {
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

	CachedDynamicMeshInstance &cached = dynamic_blas_cache[p_mesh_instance];
	cached.mesh_instance_rid = p_mesh_instance;
	cached.last_used_frame = frame_counter;

	DynamicSurfaceBLASEntry &surf_entry = cached.surfaces[p_surface_index];
	DynamicSurfaceBLASEntry::BufferSlot &slot = surf_entry.slots[p_rt_data.buffer_slot & 1u];

	if (slot.blas[0].is_valid() &&
			slot.vertex_buffer == p_rt_data.vertex_buffer &&
			slot.index_buffer == p_rt_data.index_buffer &&
			slot.vertex_count == p_rt_data.vertex_count &&
			slot.index_count == p_rt_data.index_count &&
			slot.format == p_rt_data.format) {
		if (slot.built_deform_version != p_rt_data.deform_version) {
			// Ping-pong between 2 BLAS instances so we never rebuild a BLAS in place while an earlier
			// viewport or in-flight GPU frame could still be reading it.
			uint32_t next_idx = slot.active_blas ^ 1u;
			if (!slot.blas[next_idx].is_valid()) {
				RD::AccelerationStructureGeometry geom;
				geom.flags = RD::ACCELERATION_STRUCTURE_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT;
				geom.vertex_buffer = p_rt_data.vertex_buffer;
				geom.vertex_offset = 0;
				geom.vertex_stride = p_rt_data.position_stride;
				geom.vertex_count = p_rt_data.vertex_count;
				geom.vertex_format = p_rt_data.position_compressed ? RD::DATA_FORMAT_R16G16B16A16_UNORM : RD::DATA_FORMAT_R32G32B32_SFLOAT;
				if (p_rt_data.index_buffer.is_valid()) {
					geom.index_buffer = p_rt_data.index_buffer;
					geom.index_offset = 0;
					geom.index_count = p_rt_data.index_count;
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

	if (mesh_storage && mesh_storage->mesh_instance_has_surface_vertex_buffer(p_mesh_instance, p_surface_index, slot.vertex_buffer)) {
		for (uint32_t k = 0; k < 2; k++) {
			if (slot.blas[k].is_valid()) {
				rd->free_rid(slot.blas[k]);
			}
		}
	}
	slot = DynamicSurfaceBLASEntry::BufferSlot();

	RD::AccelerationStructureGeometry geom;
	geom.flags = RD::ACCELERATION_STRUCTURE_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT;
	geom.vertex_buffer = p_rt_data.vertex_buffer;
	geom.vertex_offset = 0;
	geom.vertex_stride = p_rt_data.position_stride;
	geom.vertex_count = p_rt_data.vertex_count;
	geom.vertex_format = p_rt_data.position_compressed ? RD::DATA_FORMAT_R16G16B16A16_UNORM : RD::DATA_FORMAT_R32G32B32_SFLOAT;
	if (p_rt_data.index_buffer.is_valid()) {
		geom.index_buffer = p_rt_data.index_buffer;
		geom.index_offset = 0;
		geom.index_count = p_rt_data.index_count;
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
					for (const KeyValue<uint32_t, DynamicSurfaceBLASEntry> &S : E.value.surfaces) {
						for (uint32_t b = 0; b < 2; b++) {
							const DynamicSurfaceBLASEntry::BufferSlot &slot = S.value.slots[b];
							if (mesh_storage->mesh_instance_has_surface_vertex_buffer(E.key, S.key, slot.vertex_buffer)) {
								for (uint32_t k = 0; k < 2; k++) {
									if (slot.blas[k].is_valid()) {
										rd->free_rid(slot.blas[k]);
									}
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
	int32_t *existing = frame_texture_map.getptr(p_rd_texture);
	if (existing) {
		return *existing;
	}
	uint32_t next_slot = frame_texture_map.size();
	if (next_slot >= MAX_BINDLESS_TEXTURES) {
		return -1;
	}
	RD *rd = RD::get_singleton();
	if (!rd->texture_is_valid(p_rd_texture) || rd->texture_get_format(p_rd_texture).texture_type != RD::TEXTURE_TYPE_2D) {
		return -1;
	}
	bindless_textures.write[next_slot] = p_rd_texture;
	frame_texture_map.insert(p_rd_texture, int32_t(next_slot));
	return int32_t(next_slot);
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
	}
	uint32_t new_cap = MAX(128u, r_slot.material_buffer_capacity ? r_slot.material_buffer_capacity * 2u : 128u);
	while (new_cap < needed) {
		new_cap *= 2u;
	}
	r_slot.material_buffer = RD::get_singleton()->storage_buffer_create(new_cap * sizeof(HWRTMaterialDataGPU));
	r_slot.material_buffer_capacity = r_slot.material_buffer.is_valid() ? new_cap : 0;
}

void HWRTScene::update(const RenderDataRD *p_render_data, bool p_include_translucent_from_visible, bool p_include_reflections) {
	tlas_valid = false;
	if (!is_supported() || !p_render_data) {
		return;
	}

	RD *rd = RD::get_singleton();
	MeshStorage *mesh_storage = MeshStorage::get_singleton();
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	frame_counter++;

	// Invalidate cached MaterialRTData if any texture was replaced (e.g. texture streaming or hot reload).
	const uint64_t current_tex_epoch = texture_storage->get_rt_texture_replace_epoch();
	if (cached_texture_replace_epoch != current_tex_epoch) {
		material_cache.clear();
		cached_texture_replace_epoch = current_tex_epoch;
	}

	// Advance ring slot so multiple Editor viewports or in-flight GPU frames never clobber each other's TLAS/SSBOs.
	current_ring_slot = (current_ring_slot + 1u) % FRAME_RING_SLOTS;
	FrameRingSlot &ring = ring_slots[current_ring_slot];
	const uint32_t max_multimesh_instances = (uint32_t)CLAMP(GLOBAL_GET_CACHED(int, "rendering/raytracing/shadows/max_multimesh_instances"), 64, 65536);

	tlas_instances.clear();
	gpu_instances.clear();
	gpu_materials.clear();
	frame_texture_map.clear();
	frame_material_map.clear();

	RID default_white = texture_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	if (bindless_textures.size() != int(MAX_BINDLESS_TEXTURES)) {
		bindless_textures.resize(MAX_BINDLESS_TEXTURES);
	}
	for (uint32_t i = 0; i < MAX_BINDLESS_TEXTURES; i++) {
		bindless_textures.write[i] = default_white;
	}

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
		gpu_inst.geometry_flags = gflags;
		gpu_inst.vertex_stride = surf_rt.position_stride;
		gpu_inst.attribute_stride = surf_rt.attribute_stride;
		gpu_inst.uv_offset = surf_rt.uv_offset != UINT32_MAX ? surf_rt.uv_offset : 0;
		gpu_inst.color_offset = surf_rt.color_offset != UINT32_MAX ? surf_rt.color_offset : 0;
		gpu_inst.aabb_position[0] = surf_rt.aabb.position.x;
		gpu_inst.aabb_position[1] = surf_rt.aabb.position.y;
		gpu_inst.aabb_position[2] = surf_rt.aabb.position.z;
		gpu_inst.aabb_position[3] = 0.0f;
		gpu_inst.aabb_size[0] = surf_rt.aabb.size.x;
		gpu_inst.aabb_size[1] = surf_rt.aabb.size.y;
		gpu_inst.aabb_size[2] = surf_rt.aabb.size.z;
		gpu_inst.aabb_size[3] = 0.0f;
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

	// Deduplicate geometry instances across all shadow passes, stationary positional-light volumes, and visible instances.
	HashSet<const RenderGeometryInstance *> seen_instances;

	auto add_geometry_instance = [&](const RenderGeometryInstance *p_gi) {
		const RenderGeometryInstanceBase *ginst = static_cast<const RenderGeometryInstanceBase *>(p_gi);
		if (!ginst || !ginst->data) {
			return;
		}
		const bool instance_casts_shadows = ginst->data->cast_shadows;
		if (!instance_casts_shadows && !p_include_reflections) {
			return;
		}

		auto compute_surface_mask = [&](const MaterialStorage::MaterialRTData &mat_rt) -> uint8_t {
			uint8_t mask = 0;
			if (instance_casts_shadows) {
				if (mat_rt.is_transparent) {
					if (p_include_translucent_from_visible) {
						mask |= MASK_TRANSLUCENT_SHADOW;
					}
				} else if (mat_rt.casts_shadows) {
					mask |= MASK_OPAQUE_SHADOW;
				}
			}
			if (p_include_reflections) {
				mask |= mat_rt.is_transparent ? MASK_TRANSLUCENT_REFLECTION : MASK_OPAQUE_REFLECTION;
			}
			return mask;
		};

		if (ginst->data->base_type == RSE::INSTANCE_MESH) {
			RID mesh_rid = ginst->data->base;
			if (!mesh_rid.is_valid() || !mesh_storage->owns_mesh(mesh_rid)) {
				return;
			}

			uint32_t surface_count = 0;
			const RID *mesh_materials = mesh_storage->mesh_get_surface_count_and_materials(mesh_rid, surface_count);
			if (!mesh_materials || surface_count == 0) {
				return;
			}

			const RID *inst_materials = ginst->data->surface_materials.ptr();
			const uint32_t inst_mat_count = ginst->data->surface_materials.size();

			for (uint32_t s = 0; s < surface_count; s++) {
				RID mat_rid = ginst->data->material_override.is_valid()
						? ginst->data->material_override
						: ((s < inst_mat_count && inst_materials[s].is_valid()) ? inst_materials[s] : mesh_materials[s]);

				MaterialStorage::MaterialRTData mat_rt;
				uint32_t mat_idx = _register_frame_material(mat_rid, mat_rt);

				const uint8_t inst_mask = compute_surface_mask(mat_rt);
				if (inst_mask == 0) {
					continue;
				}

				MeshStorage::MeshSurfaceRTData surf_rt;
				if (!mesh_storage->mesh_instance_get_surface_rt_data(ginst->mesh_instance, mesh_rid, s, surf_rt)) {
					continue;
				}

				RID blas = surf_rt.is_deformed
						? _get_or_build_dynamic_surface_blas(ginst->mesh_instance, s, surf_rt)
						: _get_or_build_surface_blas(mesh_rid, s, surf_rt);
				if (!blas.is_valid()) {
					continue;
				}

				uint32_t inst_idx = gpu_instances.size();
				// Vulkan instanceCustomIndex is 24-bit.
				if (inst_idx >= (1u << 24)) {
					break;
				}

				gpu_instances.push_back(build_base_gpu_instance(surf_rt, mat_idx));

				RD::AccelerationStructureInstance tlas_inst;
				if (surf_rt.position_compressed) {
					Transform3D aabb_xform(Basis::from_scale(surf_rt.aabb.size), surf_rt.aabb.position);
					tlas_inst.transform = ginst->transform * aabb_xform;
				} else {
					tlas_inst.transform = ginst->transform;
				}
				tlas_inst.id = inst_idx;
				tlas_inst.hit_sbt_range = 0;
				tlas_inst.blas = blas;
				tlas_inst.flags = build_tlas_instance_flags(mat_rt, ginst->data->cast_double_sided_shadows);
				tlas_inst.mask = inst_mask;

				tlas_instances.push_back(tlas_inst);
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

			for (uint32_t s = 0; s < surface_count; s++) {
				RID mat_rid = ginst->data->material_override.is_valid()
						? ginst->data->material_override
						: mesh_materials[s];

				MaterialStorage::MaterialRTData mat_rt;
				uint32_t mat_idx = _register_frame_material(mat_rid, mat_rt);

				const uint8_t inst_mask = compute_surface_mask(mat_rt);
				if (inst_mask == 0) {
					continue;
				}

				MeshStorage::MeshSurfaceRTData surf_rt;
				if (!mesh_storage->mesh_get_surface_rt_data(mesh_rid, s, surf_rt)) {
					continue;
				}

				RID blas = _get_or_build_surface_blas(mesh_rid, s, surf_rt);
				if (!blas.is_valid()) {
					continue;
				}

				HWRTInstanceDataGPU base_gpu_inst = build_base_gpu_instance(surf_rt, mat_idx);
				const BitField<RD::AccelerationStructureInstanceFlagBits> inst_flags = build_tlas_instance_flags(mat_rt, ginst->data->cast_double_sided_shadows);
				const Transform3D aabb_xform = surf_rt.position_compressed
						? Transform3D(Basis::from_scale(surf_rt.aabb.size), surf_rt.aabb.position)
						: Transform3D();
				const bool apply_instance_color = mm_rt.uses_colors && mat_rt.albedo_from_vertex_color;

				for (uint32_t i = 0; i < count; i++) {
					uint32_t inst_idx = gpu_instances.size();
					// Vulkan instanceCustomIndex is 24-bit.
					if (inst_idx >= (1u << 24)) {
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
					if (mm_xform.basis.get_column(0).length_squared() < 1e-12f &&
							mm_xform.basis.get_column(1).length_squared() < 1e-12f &&
							mm_xform.basis.get_column(2).length_squared() < 1e-12f) {
						continue;
					}

					HWRTInstanceDataGPU gpu_inst = base_gpu_inst;
					if (apply_instance_color) {
						const float *colorptr = dataptr + mm_rt.color_offset_floats;
						Color c(colorptr[0], colorptr[1], colorptr[2], colorptr[3]);
						if (mat_rt.vertex_color_is_srgb) {
							c = c.srgb_to_linear();
						}
						gpu_inst.instance_color[0] = c.r;
						gpu_inst.instance_color[1] = c.g;
						gpu_inst.instance_color[2] = c.b;
						gpu_inst.instance_color[3] = c.a;
					}
					gpu_instances.push_back(gpu_inst);

					RD::AccelerationStructureInstance tlas_inst;
					if (surf_rt.position_compressed) {
						tlas_inst.transform = ginst->transform * mm_xform * aabb_xform;
					} else {
						tlas_inst.transform = ginst->transform * mm_xform;
					}
					tlas_inst.id = inst_idx;
					tlas_inst.hit_sbt_range = 0;
					tlas_inst.blas = blas;
					tlas_inst.flags = inst_flags;
					tlas_inst.mask = inst_mask;

					tlas_instances.push_back(tlas_inst);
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

	// 4. Collect off-screen/behind-camera nearby instances for ray-traced reflections.
	if (p_include_reflections && p_render_data->rt_extra_reflection_instances) {
		const LocalVector<RenderGeometryInstance *> &extra_refl = *p_render_data->rt_extra_reflection_instances;
		for (uint32_t i = 0; i < extra_refl.size(); i++) {
			const RenderGeometryInstance *gi = extra_refl[i];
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

	_prune_caches();

	tlas_valid = (err == OK);
}

RID HWRTScene::get_scene_uniform_set(RID p_shader, uint32_t p_set) const {
	ERR_FAIL_COND_V(!is_valid(), RID());
	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL_V(uniform_set_cache, RID());

	const FrameRingSlot &ring = ring_slots[current_ring_slot];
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

	return uniform_set_cache->get_cache_vec(p_shader, p_set, uniforms);
}

void HWRTScene::clear() {
	RD *rd = RD::get_singleton();
	MeshStorage *mesh_storage = MeshStorage::get_singleton();

	for (uint32_t s = 0; s < FRAME_RING_SLOTS; s++) {
		FrameRingSlot &ring = ring_slots[s];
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

	for (KeyValue<RID, CachedMesh *> &E : mesh_blas_cache) {
		CachedMesh *cached = E.value;
		if (cached) {
			if (rd && mesh_storage && mesh_storage->owns_mesh(cached->mesh_rid)) {
				for (const KeyValue<uint32_t, SurfaceBLASEntry> &S : cached->surfaces) {
					MeshStorage::MeshSurfaceRTData rt_data;
					if (S.value.blas.is_valid() &&
							mesh_storage->mesh_get_surface_rt_data(cached->mesh_rid, S.key, rt_data) &&
							rt_data.vertex_buffer == S.value.vertex_buffer &&
							rt_data.index_buffer == S.value.index_buffer) {
						rd->free_rid(S.value.blas);
					}
				}
			}
			memdelete(cached);
		}
	}
	mesh_blas_cache.clear();

	for (const KeyValue<RID, CachedDynamicMeshInstance> &E : dynamic_blas_cache) {
		if (rd && mesh_storage && mesh_storage->owns_mesh_instance(E.key)) {
			for (const KeyValue<uint32_t, DynamicSurfaceBLASEntry> &S : E.value.surfaces) {
				for (uint32_t b = 0; b < 2; b++) {
					const DynamicSurfaceBLASEntry::BufferSlot &slot = S.value.slots[b];
					if (mesh_storage->mesh_instance_has_surface_vertex_buffer(E.key, S.key, slot.vertex_buffer)) {
						for (uint32_t k = 0; k < 2; k++) {
							if (slot.blas[k].is_valid()) {
								rd->free_rid(slot.blas[k]);
							}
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
