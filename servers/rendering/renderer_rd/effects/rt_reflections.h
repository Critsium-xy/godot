/**************************************************************************/
/*  rt_reflections.h                                                      */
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
#include "servers/rendering/renderer_rd/shaders/effects/rt_reflections.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/rt_reflections_denoise.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_scene_render.h"

#define RB_SCOPE_RT_REFLECTIONS SNAME("rt_reflections")
#define RB_SCOPE_RT_REFLECTIONS_TRANSPARENT SNAME("rt_reflections_transparent")
#define RB_RT_REFLECTIONS SNAME("rt_reflections")
#define RB_RT_REFLECTIONS_RAW SNAME("rt_reflections_raw")
#define RB_RT_REFLECTIONS_HIT_DIST SNAME("rt_reflections_hit_dist")
#define RB_RT_REFLECTIONS_HIST_A SNAME("rt_reflections_hist_a")
#define RB_RT_REFLECTIONS_HIST_B SNAME("rt_reflections_hist_b")
#define RB_RT_REFLECTIONS_MOMENTS_A SNAME("rt_reflections_moments_a")
#define RB_RT_REFLECTIONS_MOMENTS_B SNAME("rt_reflections_moments_b")
#define RB_RT_REFLECTIONS_TMP SNAME("rt_reflections_tmp")
#define RB_RT_REFLECTIONS_PREV_GUIDES SNAME("rt_reflections_prev_guides")

namespace RendererRD {

class RTReflectionsEffect {
public:
	static constexpr uint32_t MAX_REFLECTION_LIGHTS = 16;

	enum LightType : uint32_t {
		LIGHT_TYPE_DIRECTIONAL = 0,
		LIGHT_TYPE_OMNI = 1,
		LIGHT_TYPE_SPOT = 2,
		LIGHT_TYPE_AREA = 3,
	};

	struct LightDesc {
		LightType type = LIGHT_TYPE_DIRECTIONAL;
		Vector3 world_pos_or_dir;
		Vector3 world_spot_dir;
		Color linear_color_energy;
		float inv_radius = 0.0f;
		float attenuation = 1.0f;
		float cos_spot_angle = 0.0f;
		float inv_spot_attenuation = 1.0f;
		bool casts_shadow = false;
		float shadow_opacity = 1.0f;
	};

	struct EnvironmentDesc {
		RID radiance_texture;
		bool radiance_is_array = false;
		bool use_reflection_cubemap = false;
		bool use_reflection_color = false;
		bool use_ambient_light = false;
		bool use_ambient_cubemap = false;
		Basis sky_inv_orientation;
		Color ambient_color_energy;
		Color reflection_color;
		float bg_energy_multiplier = 1.0f;
		float ambient_color_sky_mix = 1.0f;
		float radiance_border_size = 0.0f;
		float max_roughness_lod = 7.0f;
		float ibl_exposure_normalization = 1.0f;
		float emissive_exposure_normalization = 1.0f;

		// Optional SHaRC world-space irradiance cache from RTGI for indirect lighting on reflected hits.
		bool use_rt_gi_sharc = false;
		RID sharc_keys_buffer;
		RID sharc_resolved_buffer;
		float sharc_cell_size = 0.35f;
		float rt_gi_energy = 1.0f;
	};

	struct Settings {
		float max_roughness = 0.75f;
		float max_distance = 100.0f;
		float normal_bias = 0.01f;
		bool half_resolution = false;
		bool bilateral_upsample = true;
		bool raytraced_hit_shadows = true;
		bool hybrid_ssr = false;
		bool resolve_ssr = false;
		bool skip_denoise = false;
	};

	struct RenderBuffers {
		Size2i allocated_size;
		Size2i allocated_output_size;
		uint32_t allocated_views = 0;
		uint32_t history_index = 0;
		uint32_t frame_index = 0;
		uint32_t warmup_frames = 0;
		bool history_valid = false;
		uint64_t prev_settings_hash = 0;
		Projection prev_projections[RendererSceneRender::MAX_RENDER_VIEWS];
		Transform3D prev_cam_transform;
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
		float sky_inv_orientation[16] = {};
		float ambient_color_energy[4] = {};
		float reflection_color_sky_mix[4] = {};
		float sky_params[4] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		float max_roughness = 0.75f;
		float max_distance = 100.0f;
		float normal_bias = 0.01f;
		uint32_t frame_index = 0;
		uint32_t flags = 0;
		uint32_t light_count = 0;
		float sharc_cell_size = 0.35f;
		float rt_gi_energy = 1.0f;
		LightGPU lights[MAX_REFLECTION_LIGHTS];
	};
	static_assert(sizeof(TraceUBO) == 1312);

	struct TemporalUBO {
		float inv_projection[16] = {};
		float reprojection[16] = {};
		float prev_view_proj[16] = {};
		float prev_inv_projection[16] = {};
		float cam_transform[16] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		uint32_t history_valid = 0;
		float max_history_weight = 24.0f;
		uint32_t half_res = 0;
		uint32_t pad0 = 0;
	};

	struct GuideUBO {
		float inv_projection[16] = {};
		float cam_transform[16] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		uint32_t half_res = 0;
		uint32_t pad0 = 0;
		uint32_t pad1 = 0;
		uint32_t pad2 = 0;
	};

	struct AtrousUBO {
		float inv_projection[16] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		int32_t step_size = 1;
		float phi_color = 4.0f;
		float max_roughness = 0.75f;
		uint32_t flags = 0;
	};

	struct UpsampleUBO {
		float inv_projection[16] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		float max_roughness = 0.75f;
		float pad0 = 0.0f;
		float pad1 = 0.0f;
		float pad2 = 0.0f;
	};

	enum TraceMode {
		TRACE_MODE_OCTMAP_2D,
		TRACE_MODE_OCTMAP_ARRAY,
		TRACE_MODE_MAX,
	};

	enum DenoiseMode {
		DENOISE_MODE_TEMPORAL,
		DENOISE_MODE_STORE_GUIDES,
		DENOISE_MODE_ATROUS,
		DENOISE_MODE_UPSAMPLE,
		DENOISE_MODE_MAX,
	};

	RtReflectionsShaderRD trace_shader;
	RID trace_shader_version;
	RID trace_pipelines[TRACE_MODE_MAX];

	RtReflectionsDenoiseShaderRD denoise_shader;
	RID denoise_shader_version;
	RID denoise_pipelines[DENOISE_MODE_MAX];

	RID trace_ubo;
	RID temporal_ubo;
	RID guide_ubo;
	RID atrous_ubo;
	RID upsample_ubo;
	RID dummy_sharc_buffer;

	bool initialized = false;

	void _allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, const StringName &p_rb_scope, RenderBuffers &r_rt_buffers, const Size2i &p_trace_size, const Size2i &p_output_size);

public:
	bool is_initialized() const { return initialized; }

	void render(
			Ref<RenderSceneBuffersRD> p_render_buffers,
			const StringName &p_rb_scope,
			RenderBuffers &r_rt_buffers,
			const HWRTScene &p_hwrt_scene,
			const RID *p_depth_slices,
			const RID *p_normal_roughness_slices,
			const RID *p_occluder_depth_slices,
			const RID *p_ssr_slices,
			bool p_trace_opaque_only,
			const Projection *p_projections,
			const Transform3D &p_cam_transform,
			const LocalVector<LightDesc> &p_lights,
			const EnvironmentDesc &p_env,
			const Settings &p_settings,
			const Vector2 &p_taa_jitter = Vector2(),
			bool p_flip_y = true);

	RTReflectionsEffect();
	~RTReflectionsEffect();
};

} // namespace RendererRD
