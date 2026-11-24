/**************************************************************************/
/*  hwrt_scene.h                                                          */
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

#pragma once

#include "core/math/projection.h"
#include "core/templates/hash_map.h"
#include "core/templates/local_vector.h"
#include "servers/rendering/renderer_rd/shaders/effects/hwrt_scene_debug.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/mesh_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/storage/utilities.h"

#define RB_SCOPE_HWRT_DEBUG SNAME("hwrt_debug")
#define RB_HWRT_DEBUG SNAME("hwrt_debug")

class RenderDataRD;
class RenderGeometryInstance;

namespace RendererRD {

class HWRTScene {
public:
	static constexpr uint32_t MAX_BINDLESS_TEXTURES = 512;

	enum MaskBits : uint8_t {
		MASK_OPAQUE_SHADOW = (1 << 0),
		MASK_TRANSLUCENT_SHADOW = (1 << 1),
		MASK_ALL_SHADOW = MASK_OPAQUE_SHADOW | MASK_TRANSLUCENT_SHADOW,
		MASK_OPAQUE_REFLECTION = (1 << 2),
		MASK_TRANSLUCENT_REFLECTION = (1 << 3),
		MASK_ALL_REFLECTION = MASK_OPAQUE_REFLECTION | MASK_TRANSLUCENT_REFLECTION,
		MASK_OPAQUE_AO = (1 << 4),
	};

	enum GeometryFlags : uint32_t {
		GEOM_FLAG_INDEX_16BIT = (1u << 0),
		GEOM_FLAG_COMPRESSED = (1u << 1),
		GEOM_FLAG_HAS_UV = (1u << 2),
		GEOM_FLAG_HAS_COLOR = (1u << 3),
		GEOM_FLAG_HAS_INDEX = (1u << 4),
		GEOM_FLAG_POS_COMPRESSED = (1u << 5),
		GEOM_FLAG_PROXY_LOD = (1u << 6),
		GEOM_FLAG_DYNAMIC_DEFORM = (1u << 7),
	};

	enum MaterialFlags : uint32_t {
		MAT_FLAG_TRANSPARENT = (1u << 0),
		MAT_FLAG_ALPHA_SCISSOR = (1u << 1),
		MAT_FLAG_DOUBLE_SIDED = (1u << 2),
		MAT_FLAG_ALBEDO_FROM_VCOLOR = (1u << 3),
		MAT_FLAG_VCOLOR_SRGB = (1u << 4),
		MAT_FLAG_EMISSION_MULTIPLY = (1u << 5),
	};

	struct HWRTInstanceDataGPU {
		uint64_t vertex_address = 0;
		uint64_t attribute_address = 0;
		uint64_t index_address = 0;
		uint32_t material_index = 0;
		uint32_t geometry_flags = 0;
		uint32_t vertex_stride = 0;
		uint32_t attribute_stride = 0;
		uint32_t uv_offset = 0;
		uint32_t color_offset = 0;
		float aabb_position[4] = {};
		float aabb_size[4] = {};
		float uv_scale[4] = {};
		float instance_color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
	};
	static_assert(sizeof(HWRTInstanceDataGPU) == 112);

	struct HWRTMaterialDataGPU {
		float albedo_color[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
		float emission_roughness[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
		float uv1_scale_metallic[4] = { 1.0f, 1.0f, 1.0f, 0.0f };
		float uv1_offset_trans[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
		int32_t albedo_tex_index = -1;
		int32_t roughness_tex_index = -1;
		int32_t emission_tex_index = -1;
		uint32_t flags = 0;
		float alpha_scissor_threshold = 0.5f;
		float emission_energy = 1.0f;
		int32_t metallic_tex_index = -1;
		uint32_t texture_channels = 1u; // bits [0..2]=roughness channel, bits [3..5]=metallic channel
	};
	static_assert(sizeof(HWRTMaterialDataGPU) == 96);

	enum LODSimplificationMode : int {
		LOD_SIMPLIFY_OFF = 0,
		LOD_SIMPLIFY_REFLECTIONS_GI = 1,
		LOD_SIMPLIFY_REFLECTIONS_GI_DISTANT_SHADOWS = 2,
		LOD_SIMPLIFY_ALL = 3,
	};

	struct SceneStats {
		uint32_t tlas_instances = 0;
		uint32_t proxy_lod_instances = 0;
		uint32_t culled_small_instances = 0;
		uint32_t culled_distance_instances = 0;
		uint32_t frozen_dynamic_instances = 0;
		uint64_t lod0_triangles = 0;
		uint64_t actual_triangles = 0;
	};

private:
	struct SurfaceBLASEntry {
		RID blas;
		RID vertex_buffer;
		RID index_buffer;
		uint32_t vertex_count = 0;
		uint32_t index_count = 0;
		uint32_t lod_index = 0;
		uint64_t format = 0;
	};

	struct CachedMesh {
		RID mesh_rid;
		// Keyed by (uint64_t(surface_index) << 32) | uint64_t(lod_index) so LOD0 and Proxy LOD BLASes coexist cleanly.
		HashMap<uint64_t, SurfaceBLASEntry> surfaces;
		DependencyTracker dependency_tracker;
		HWRTScene *owner = nullptr;
	};

	HashMap<RID, CachedMesh *> mesh_blas_cache;

	static constexpr uint32_t DYNAMIC_BLAS_RING_SLOTS = 4;

	struct DynamicSurfaceBLASEntry {
		struct BufferSlot {
			RID blas[DYNAMIC_BLAS_RING_SLOTS];
			uint32_t active_blas = 0;
			RID vertex_buffer;
			RID index_buffer;
			uint32_t vertex_count = 0;
			uint32_t index_count = 0;
			uint32_t lod_index = 0;
			uint64_t format = 0;
			uint64_t built_deform_version = 0;
		};
		BufferSlot slots[2];
	};

	struct CachedDynamicMeshInstance {
		RID mesh_instance_rid;
		// Keyed by (uint64_t(surface_index) << 32) | uint64_t(lod_index).
		HashMap<uint64_t, DynamicSurfaceBLASEntry> surfaces;
		uint64_t last_used_frame = 0;
	};

	HashMap<RID, CachedDynamicMeshInstance> dynamic_blas_cache;
	uint64_t frame_counter = 0;
	SceneStats last_stats;

	struct CachedMaterial {
		uint64_t rt_version = 0;
		MaterialStorage::MaterialRTData data;
	};
	HashMap<RID, CachedMaterial> material_cache;
	uint64_t cached_texture_replace_epoch = 0;

	struct SceneUniformSetKey {
		RID shader;
		uint32_t set = 0;

		bool operator==(const SceneUniformSetKey &p_other) const {
			return shader == p_other.shader && set == p_other.set;
		}
	};

	struct SceneUniformSetKeyHasher {
		static _FORCE_INLINE_ uint32_t hash(const SceneUniformSetKey &p_key) {
			uint32_t h = hash_murmur3_one_64(p_key.shader.get_id());
			return hash_fmix32(hash_murmur3_one_32(p_key.set, h));
		}
	};

	struct CachedSceneUniformSet {
		RID uniform_set;
		uint64_t texture_epoch = 0;
		RID tlas;
		RID instance_buffer;
		RID material_buffer;
	};

	static constexpr uint32_t FRAME_RING_SLOTS = 3;
	struct FrameRingSlot {
		RID tlas;
		uint32_t tlas_capacity = 0;
		RID instance_buffer;
		uint32_t instance_buffer_capacity = 0;
		RID material_buffer;
		uint32_t material_buffer_capacity = 0;
		mutable HashMap<SceneUniformSetKey, CachedSceneUniformSet, SceneUniformSetKeyHasher> uniform_sets;
	};
	FrameRingSlot ring_slots[FRAME_RING_SLOTS];
	uint32_t current_ring_slot = 0;
	bool tlas_valid = false;

	LocalVector<RD::AccelerationStructureInstance> tlas_instances;
	LocalVector<HWRTInstanceDataGPU> gpu_instances;
	LocalVector<HWRTMaterialDataGPU> gpu_materials;
	Vector<RID> bindless_textures;
	uint64_t bindless_texture_last_used[MAX_BINDLESS_TEXTURES] = {};
	HashMap<RID, int32_t> persistent_texture_map;
	uint64_t texture_table_epoch = 1;
	HashMap<RID, uint32_t> frame_material_map;

	static void _mesh_dependency_changed(Dependency::DependencyChangedNotification p_notification, DependencyTracker *p_tracker);
	static void _mesh_dependency_deleted(const RID &p_dependency, DependencyTracker *p_tracker);

	static _FORCE_INLINE_ uint64_t _make_surface_lod_key(uint32_t p_surface_index, uint32_t p_lod_index) {
		return (uint64_t(p_surface_index) << 32) | uint64_t(p_lod_index);
	}

	RID _get_or_build_surface_blas(RID p_mesh, uint32_t p_surface_index, const MeshStorage::MeshSurfaceRTData &p_rt_data);
	RID _get_or_build_dynamic_surface_blas(RID p_mesh_instance, uint32_t p_surface_index, const MeshStorage::MeshSurfaceRTData &p_rt_data, bool p_allow_rebuild, bool &r_frozen_reuse);
	void _prune_caches();
	uint32_t _register_frame_material(RID p_material, MaterialStorage::MaterialRTData &r_rt_data);
	int32_t _register_frame_texture(RID p_rd_texture);
	void _ensure_tlas_capacity(FrameRingSlot &r_slot, uint32_t p_count);
	void _ensure_instance_buffer_capacity(FrameRingSlot &r_slot, uint32_t p_count);
	void _ensure_material_buffer_capacity(FrameRingSlot &r_slot, uint32_t p_count);

	struct DebugUBO {
		float inv_projection[16] = {};
		float cam_transform[16] = {};
		int32_t screen_size[2] = {};
		uint32_t mode = 0;
		uint32_t flags = 0;
		float max_distance = 200.0f;
		float pad0 = 0.0f;
		float pad1 = 0.0f;
		float pad2 = 0.0f;
	};
	static_assert(sizeof(DebugUBO) == 160);

	HwrtSceneDebugShaderRD debug_shader;
	RID debug_shader_version;
	RID debug_pipeline;
	RID debug_ubo;
	bool debug_initialized = false;
	Size2i debug_allocated_size;

	void _ensure_debug_initialized();

public:
	static bool is_supported();

	void update(const RenderDataRD *p_render_data, bool p_include_translucent_from_visible = true, bool p_include_reflections = false, bool p_include_ao = false);
	bool is_valid() const { return tlas_valid && ring_slots[current_ring_slot].tlas.is_valid(); }

	RID get_tlas() const { return ring_slots[current_ring_slot].tlas; }
	RID get_scene_uniform_set(RID p_shader, uint32_t p_set) const;
	const SceneStats &get_last_stats() const { return last_stats; }
	RID render_debug(Ref<RenderSceneBuffersRD> p_render_buffers, const Projection &p_projection, const Transform3D &p_cam_transform, uint32_t p_mode, float p_max_distance);

	void clear();

	HWRTScene();
	~HWRTScene();
};

} // namespace RendererRD
