/**************************************************************************/
/*  rt_ao.h                                                               */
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
#include "core/math/transform_3d.h"
#include "servers/rendering/renderer_rd/effects/hwrt_scene.h"
#include "servers/rendering/renderer_rd/shaders/effects/rt_ao.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/rt_ao_denoise.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_scene_render.h"

#define RB_SCOPE_RT_AO SNAME("rt_ao")
#define RB_RT_AO SNAME("rt_ao")
#define RB_RT_AO_GRAY SNAME("rt_ao_gray")
#define RB_RT_AO_RAW SNAME("rt_ao_raw")
#define RB_RT_AO_HIST_A SNAME("rt_ao_hist_a")
#define RB_RT_AO_HIST_B SNAME("rt_ao_hist_b")
#define RB_RT_AO_MOMENTS_A SNAME("rt_ao_moments_a")
#define RB_RT_AO_MOMENTS_B SNAME("rt_ao_moments_b")
#define RB_RT_AO_TMP_A SNAME("rt_ao_tmp_a")
#define RB_RT_AO_TMP_B SNAME("rt_ao_tmp_b")
#define RB_RT_AO_VAR_A SNAME("rt_ao_var_a")
#define RB_RT_AO_VAR_B SNAME("rt_ao_var_b")
#define RB_RT_AO_PREV_GUIDES SNAME("rt_ao_prev_guides")

namespace RendererRD {

class RTAOEffect {
public:
	struct Settings {
		float radius = 1.0f;
		float intensity = 2.0f;
		float power = 1.5f;
		float horizon = 0.06f;
		float normal_bias = 0.0008f;
		float falloff = 1.0f;
		uint32_t samples_per_pixel = 2;
		uint32_t denoise_iterations = 3;
		bool half_resolution = true;
		bool alpha_test = true;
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
		uint64_t prev_settings_hash = 0;
		Projection prev_projections[RendererSceneRender::MAX_RENDER_VIEWS];
		Transform3D prev_cam_transform;
	};

private:
	struct TraceUBO {
		float inv_projection[16] = {};
		float cam_transform[16] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		float radius = 1.0f;
		float horizon = 0.06f;
		float normal_bias = 0.0008f;
		float falloff = 1.0f;
		uint32_t sample_count = 2;
		uint32_t frame_index = 0;
		uint32_t flags = 0;
		uint32_t pad0 = 0;
	};
	static_assert(sizeof(TraceUBO) == 176);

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
		uint32_t pad0 = 0;
	};
	static_assert(sizeof(TemporalUBO) == 288);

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
		float phi_ao = 2.0f;
		uint32_t half_res = 1;
		uint32_t pad0 = 0;
	};
	static_assert(sizeof(AtrousUBO) == 96);

	struct ResolveUBO {
		float inv_projection[16] = {};
		float cam_transform[16] = {};
		int32_t trace_size[2] = {};
		int32_t full_size[2] = {};
		float intensity = 2.0f;
		float power = 1.5f;
		uint32_t half_res = 1;
		uint32_t pad0 = 0;
	};
	static_assert(sizeof(ResolveUBO) == 160);

	enum DenoiseMode {
		DENOISE_MODE_TEMPORAL,
		DENOISE_MODE_STORE_GUIDES,
		DENOISE_MODE_ATROUS,
		DENOISE_MODE_RESOLVE,
		DENOISE_MODE_MAX,
	};

	RtAoShaderRD trace_shader;
	RID trace_shader_version;
	RID trace_pipeline;

	RtAoDenoiseShaderRD denoise_shader;
	RID denoise_shader_version;
	RID denoise_pipelines[DENOISE_MODE_MAX];

	RID trace_ubo;
	RID temporal_ubo;
	RID guide_ubo;
	RID atrous_ubo;
	RID resolve_ubo;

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
			const Settings &p_settings,
			const Vector2 &p_taa_jitter = Vector2(),
			bool p_flip_y = true);

	RTAOEffect();
	~RTAOEffect();
};

} // namespace RendererRD
