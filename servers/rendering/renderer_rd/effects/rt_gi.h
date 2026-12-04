/**************************************************************************/
/*  rt_gi.h                                                               */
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

#include "core/math/basis.h"
#include "core/math/color.h"
#include "core/math/projection.h"
#include "core/math/transform_3d.h"
#include "core/templates/local_vector.h"
#include "servers/rendering/renderer_rd/effects/hwrt_scene.h"
#include "servers/rendering/renderer_rd/effects/rt_reflections.h"
#include "servers/rendering/renderer_rd/shaders/effects/rt_gi.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/rt_gi_denoise.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_scene_render.h"

#define RB_SCOPE_RT_GI SNAME("rt_gi")
#define RB_RT_GI SNAME("rt_gi")
#define RB_RT_GI_RAW_IRRAD SNAME("rt_gi_raw_irrad")
#define RB_RT_GI_RAW_SH SNAME("rt_gi_raw_sh")
#define RB_RT_GI_HIST_IRRAD_A SNAME("rt_gi_hist_irrad_a")
#define RB_RT_GI_HIST_IRRAD_B SNAME("rt_gi_hist_irrad_b")
#define RB_RT_GI_HIST_SH_A SNAME("rt_gi_hist_sh_a")
#define RB_RT_GI_HIST_SH_B SNAME("rt_gi_hist_sh_b")
#define RB_RT_GI_STAB_IRRAD_A SNAME("rt_gi_stab_irrad_a")
#define RB_RT_GI_STAB_IRRAD_B SNAME("rt_gi_stab_irrad_b")
#define RB_RT_GI_STAB_SH_A SNAME("rt_gi_stab_sh_a")
#define RB_RT_GI_STAB_SH_B SNAME("rt_gi_stab_sh_b")
#define RB_RT_GI_MOMENTS_A SNAME("rt_gi_moments_a")
#define RB_RT_GI_MOMENTS_B SNAME("rt_gi_moments_b")
#define RB_RT_GI_TMP_IRRAD_A SNAME("rt_gi_tmp_irrad_a")
#define RB_RT_GI_TMP_IRRAD_B SNAME("rt_gi_tmp_irrad_b")
#define RB_RT_GI_TMP_SH_A SNAME("rt_gi_tmp_sh_a")
#define RB_RT_GI_TMP_SH_B SNAME("rt_gi_tmp_sh_b")
#define RB_RT_GI_PREV_GUIDES SNAME("rt_gi_prev_guides")

namespace RendererRD {

class RTGIEffect {
public:
	static constexpr uint32_t MAX_GI_LIGHTS = RTReflectionsEffect::MAX_REFLECTION_LIGHTS;
	static constexpr uint32_t SHARC_CAPACITY = 65536u;
	static constexpr uint32_t RESERVOIR_STRIDE_BYTES = 48u; // 3 x vec4

	enum MultiBounceMode : int {
		MULTI_BOUNCE_OFF = 0,
		MULTI_BOUNCE_SCREEN_FEEDBACK = 1,
		MULTI_BOUNCE_SHARC_WORLD_CACHE = 2,
	};

	struct Settings {
		uint32_t samples_per_pixel = 1;
		bool half_resolution = true;
		float max_distance = 40.0f;
		float energy = 1.0f;
		float normal_bias = 0.004f;
		bool raytraced_hit_shadows = true;
		MultiBounceMode multi_bounce = MULTI_BOUNCE_SHARC_WORLD_CACHE;
		float bounce_energy = 0.85f;
		float sharc_cell_size = 0.35f;
		uint32_t denoise_iterations = 4;
		float firefly_clamp = 10.0f;
		bool skip_denoise = false;
	};

	struct RenderBuffers {
		Size2i allocated_full_size;
		Size2i allocated_trace_size;
		uint32_t allocated_views = 0;
		uint32_t history_index = 0;
		uint32_t frame_index = 0;
		uint32_t warmup_frames = 0;
		bool history_valid = false;
		bool denoise_history_valid = false;
		uint64_t prev_settings_hash = 0;
		Projection prev_projections[RendererSceneRender::MAX_RENDER_VIEWS];
		Transform3D prev_cam_transform;

		// Per-view ReSTIR GI Reservoir SSBOs (48 bytes/trace-pixel).
		RID reservoir_initial[RendererSceneRender::MAX_RENDER_VIEWS];
		RID reservoir_hist_a[RendererSceneRender::MAX_RENDER_VIEWS];
		RID reservoir_hist_b[RendererSceneRender::MAX_RENDER_VIEWS];
		uint32_t reservoir_pixel_capacity = 0;
		uint32_t reservoir_views = 0;

		// Per-viewport SHaRC World-Space Spatial Hash Radiance Cache SSBOs (~2.75 MB total when active).
		RID sharc_keys_buffer;
		RID sharc_accum_buffer;
		RID sharc_resolved_buffer;
		RID sharc_meta_buffer;
		float cached_sharc_cell_size = -1.0f;
		bool sharc_was_active = false;
		bool sharc_dirty = true;

		void clear_sharc_cache() {
			RD *rd = RD::get_singleton();
			if (!rd) {
				return;
			}
			if (sharc_keys_buffer.is_valid()) {
				rd->buffer_clear(sharc_keys_buffer, 0, SHARC_CAPACITY * sizeof(uint32_t));
			}
			if (sharc_accum_buffer.is_valid()) {
				rd->buffer_clear(sharc_accum_buffer, 0, SHARC_CAPACITY * sizeof(uint32_t) * 4);
			}
			if (sharc_resolved_buffer.is_valid()) {
				rd->buffer_clear(sharc_resolved_buffer, 0, SHARC_CAPACITY * sizeof(float) * 4);
			}
			if (sharc_meta_buffer.is_valid()) {
				rd->buffer_clear(sharc_meta_buffer, 0, SHARC_CAPACITY * sizeof(uint32_t) * 2);
			}
			sharc_dirty = false;
		}

		bool ensure_sharc_buffers() {
			if (sharc_keys_buffer.is_valid() && sharc_accum_buffer.is_valid() && sharc_resolved_buffer.is_valid() && sharc_meta_buffer.is_valid()) {
				return true;
			}
			free_sharc_buffers();
			RD *rd = RD::get_singleton();
			if (!rd) {
				return false;
			}
			sharc_keys_buffer = rd->storage_buffer_create(SHARC_CAPACITY * sizeof(uint32_t));
			sharc_accum_buffer = rd->storage_buffer_create(SHARC_CAPACITY * sizeof(uint32_t) * 4);
			sharc_resolved_buffer = rd->storage_buffer_create(SHARC_CAPACITY * sizeof(float) * 4);
			sharc_meta_buffer = rd->storage_buffer_create(SHARC_CAPACITY * sizeof(uint32_t) * 2);
			if (!sharc_keys_buffer.is_valid() || !sharc_accum_buffer.is_valid() || !sharc_resolved_buffer.is_valid() || !sharc_meta_buffer.is_valid()) {
				free_sharc_buffers();
				return false;
			}
			clear_sharc_cache();
			return true;
		}

		void free_sharc_buffers() {
			RD *rd = RD::get_singleton();
			if (rd) {
				if (sharc_keys_buffer.is_valid()) {
					rd->free_rid(sharc_keys_buffer);
				}
				if (sharc_accum_buffer.is_valid()) {
					rd->free_rid(sharc_accum_buffer);
				}
				if (sharc_resolved_buffer.is_valid()) {
					rd->free_rid(sharc_resolved_buffer);
				}
				if (sharc_meta_buffer.is_valid()) {
					rd->free_rid(sharc_meta_buffer);
				}
			}
			sharc_keys_buffer = RID();
			sharc_accum_buffer = RID();
			sharc_resolved_buffer = RID();
			sharc_meta_buffer = RID();
			cached_sharc_cell_size = -1.0f;
			sharc_was_active = false;
			sharc_dirty = true;
		}

		void free_reservoirs() {
			RD *rd = RD::get_singleton();
			for (uint32_t v = 0; v < RendererSceneRender::MAX_RENDER_VIEWS; v++) {
				if (rd) {
					if (reservoir_initial[v].is_valid()) {
						rd->free_rid(reservoir_initial[v]);
					}
					if (reservoir_hist_a[v].is_valid()) {
						rd->free_rid(reservoir_hist_a[v]);
					}
					if (reservoir_hist_b[v].is_valid()) {
						rd->free_rid(reservoir_hist_b[v]);
					}
				}
				reservoir_initial[v] = RID();
				reservoir_hist_a[v] = RID();
				reservoir_hist_b[v] = RID();
			}
			reservoir_pixel_capacity = 0;
			reservoir_views = 0;
		}

		~RenderBuffers() {
			free_reservoirs();
			free_sharc_buffers();
		}
	};

private:
	struct LightGPU {
		float pos_or_dir[4] = {};
		float color_range[4] = {};
		float spot_dir_cos[4] = {};
		float params[4] = {};
	};
	static_assert(sizeof(LightGPU) == 64);

	struct TraceUBO {
		float inv_projection[16] = {};
		float cam_transform[16] = {};
		float prev_view_proj[16] = {};
		float prev_inv_projection[16] = {};
		float sky_inv_orientation[16] = {};
		float ambient_color_energy[4] = {};
		float reflection_color_sky_mix[4] = {};
		float sky_params[4] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		int32_t sharc_grid_size[2] = {};
		float max_distance = 40.0f;
		float normal_bias = 0.004f;
		float bounce_energy = 0.85f;
		float sharc_cell_size = 0.35f;
		float firefly_clamp = 10.0f;
		uint32_t sample_count = 1;
		uint32_t frame_index = 0;
		uint32_t flags = 0;
		uint32_t light_count = 0;
		uint32_t pad0 = 0;
		LightGPU lights[MAX_GI_LIGHTS];
	};
	static_assert(sizeof(TraceUBO) == 1456);

	struct ReSTIRUBO {
		float inv_projection[16] = {};
		float cam_transform[16] = {};
		float reprojection[16] = {};
		float prev_inv_projection[16] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		float max_distance = 40.0f;
		float normal_bias = 0.004f;
		float firefly_clamp = 10.0f;
		uint32_t frame_index = 0;
		uint32_t history_valid = 0;
		uint32_t half_res = 1;
		uint32_t has_velocity = 0;
		uint32_t pad1 = 0;
	};
	static_assert(sizeof(ReSTIRUBO) == 304);

	struct TemporalUBO {
		float inv_projection[16] = {};
		float reprojection[16] = {};
		float prev_inv_projection[16] = {};
		float cam_transform[16] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		uint32_t history_valid = 0;
		float max_history_weight = 24.0f;
		uint32_t half_res = 1;
		uint32_t flags = 0; // bit 0: has_velocity, bit 1: has_sharc
		float sharc_cell_size = 0.35f;
		float pad1 = 0.0f;
		float pad2 = 0.0f;
		float pad3 = 0.0f;
	};
	static_assert(sizeof(TemporalUBO) == 304);

	struct GuideUBO {
		float inv_projection[16] = {};
		float cam_transform[16] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		uint32_t half_res = 1;
		uint32_t pad0 = 0;
		uint32_t pad1 = 0;
		uint32_t pad2 = 0;
	};
	static_assert(sizeof(GuideUBO) == 160);

	struct AtrousUBO {
		float inv_projection[16] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		int32_t step_size = 1;
		float phi_color = 4.0f;
		uint32_t half_res = 1;
		uint32_t pad0 = 0;
	};
	static_assert(sizeof(AtrousUBO) == 96);

	struct StabilizeUBO {
		float inv_projection[16] = {};
		float reprojection[16] = {};
		float prev_inv_projection[16] = {};
		float cam_transform[16] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		uint32_t history_valid = 0;
		uint32_t half_res = 1;
		float blend_factor = 0.14f;
		uint32_t has_velocity = 0;
	};
	static_assert(sizeof(StabilizeUBO) == 288);

	struct ResolveUBO {
		float inv_projection[16] = {};
		float cam_transform[16] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		float energy = 1.0f;
		uint32_t half_res = 1;
		uint32_t pad0 = 0;
		uint32_t pad1 = 0;
	};
	static_assert(sizeof(ResolveUBO) == 160);

	enum TraceMode {
		TRACE_MODE_PRIMARY_2D,
		TRACE_MODE_PRIMARY_ARRAY,
		TRACE_MODE_RESTIR_TEMPORAL,
		TRACE_MODE_RESTIR_SPATIAL,
		TRACE_MODE_SHARC_UPDATE_2D,
		TRACE_MODE_SHARC_UPDATE_ARRAY,
		TRACE_MODE_SHARC_RESOLVE,
		TRACE_MODE_MAX,
	};

	enum DenoiseMode {
		DENOISE_MODE_TEMPORAL,
		DENOISE_MODE_STORE_GUIDES,
		DENOISE_MODE_ATROUS,
		DENOISE_MODE_STABILIZE,
		DENOISE_MODE_RESOLVE,
		DENOISE_MODE_MAX,
	};

	RtGiShaderRD trace_shader;
	RID trace_shader_version;
	RID trace_pipelines[TRACE_MODE_MAX];

	RtGiDenoiseShaderRD denoise_shader;
	RID denoise_shader_version;
	RID denoise_pipelines[DENOISE_MODE_MAX];

	RID trace_ubo;
	RID restir_ubo;
	RID temporal_ubo;
	RID guide_ubo;
	RID atrous_ubo;
	RID stabilize_ubo;
	RID resolve_ubo;

	// Dummy zeroed fallback SSBO bound when SHaRC is disabled for a viewport.
	RID sharc_dummy_buffer;

	bool initialized = false;

	void _allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &r_rt_buffers, const Size2i &p_full_size, const Size2i &p_trace_size);

public:
	bool is_initialized() const { return initialized; }

	void render(
			Ref<RenderSceneBuffersRD> p_render_buffers,
			RenderBuffers &r_rt_buffers,
			const HWRTScene &p_hwrt_scene,
			const RID *p_normal_roughness_slices,
			const Projection *p_projections,
			const Transform3D &p_cam_transform,
			const LocalVector<RTReflectionsEffect::LightDesc> &p_lights,
			const RTReflectionsEffect::EnvironmentDesc &p_env,
			const Settings &p_settings,
			const Vector2 &p_taa_jitter = Vector2(),
			bool p_flip_y = true);

	RTGIEffect();
	~RTGIEffect();
};

} // namespace RendererRD
