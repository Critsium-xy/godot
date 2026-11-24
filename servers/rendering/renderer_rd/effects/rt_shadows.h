/**************************************************************************/
/*  rt_shadows.h                                                          */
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
#include "core/templates/local_vector.h"
#include "servers/rendering/renderer_rd/effects/hwrt_scene.h"
#include "servers/rendering/renderer_rd/pipeline_cache_rd.h"
#include "servers/rendering/renderer_rd/shaders/effects/rt_shadows.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/effects/rt_shadows_denoise.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/renderer_scene_render.h"

#define RB_SCOPE_RT_SHADOWS SNAME("rt_shadows")
#define RB_RT_SHADOWS SNAME("rt_shadows")
#define RB_RT_SHADOWS_RAW SNAME("rt_shadows_raw")
#define RB_RT_SHADOWS_HIST_A SNAME("rt_shadows_hist_a")
#define RB_RT_SHADOWS_HIST_B SNAME("rt_shadows_hist_b")
#define RB_RT_SHADOWS_MOMENTS_A SNAME("rt_shadows_moments_a")
#define RB_RT_SHADOWS_MOMENTS_B SNAME("rt_shadows_moments_b")
#define RB_RT_SHADOWS_TMP SNAME("rt_shadows_tmp")
#define RB_RT_SHADOWS_PREV_GUIDES SNAME("rt_shadows_prev_guides")

namespace RendererRD {

class RTShadowsEffect {
public:
	static constexpr uint32_t MAX_RT_SHADOW_LIGHTS = 8;

	enum LightType : uint32_t {
		LIGHT_TYPE_DIRECTIONAL = 0,
		LIGHT_TYPE_OMNI = 1,
		LIGHT_TYPE_SPOT = 2,
		LIGHT_TYPE_AREA = 3,
	};

	struct LightDesc {
		LightType type = LIGHT_TYPE_DIRECTIONAL;
		Vector3 world_pos_or_dir;
		Vector3 world_forward_dir;
		Vector3 area_u;
		Vector3 area_v;
		float range = 0.0f;
		float radius_or_tan_half_angle = 0.0f;
		float cos_spot_angle = 0.0f;
		uint32_t layer_index = 0;
		bool soft_shadow = false;
		uint64_t light_id = 0;
	};

	struct Settings {
		bool colored_translucent_shadows = true;
		uint32_t max_translucent_bounces = 8;
		uint32_t soft_shadow_samples = 1;
		float normal_bias = 0.004f;
		bool skip_denoise = false;
	};

	struct RenderBuffers {
		uint32_t allocated_layers = 0;
		uint32_t history_index = 0;
		uint32_t frame_index = 0;
		uint32_t warmup_frames = 0;
		bool history_valid = false;
		uint64_t prev_lights_hash = 0;
		uint64_t prev_settings_hash = 0;
		Projection prev_projections[RendererSceneRender::MAX_RENDER_VIEWS];
		Transform3D prev_cam_transform;
	};

private:
	struct TraceUBO {
		float inv_projection[16];
		float cam_transform[16];
		float light_pos_or_dir[4];
		float light_dir_spot[4];
		float light_area_u[4];
		float light_area_v[4];
		int32_t screen_size[2];
		uint32_t light_type;
		uint32_t flags;
		uint32_t sample_count;
		uint32_t max_translucent_bounces;
		uint32_t frame_index;
		float normal_bias;
	};

	struct TemporalUBO {
		float inv_projection[16];
		float reprojection[16];
		float prev_inv_projection[16];
		float cam_transform[16];
		int32_t screen_size[2];
		uint32_t history_valid;
		float max_history_weight;
	};

	struct GuideUBO {
		float inv_projection[16];
		float cam_transform[16];
		int32_t screen_size[2];
		uint32_t pad0;
		uint32_t pad1;
	};

	struct AtrousUBO {
		float inv_projection[16];
		int32_t screen_size[2];
		int32_t step_size;
		float phi_color;
	};

	enum DenoiseMode {
		DENOISE_MODE_TEMPORAL,
		DENOISE_MODE_STORE_GUIDES,
		DENOISE_MODE_ATROUS,
		DENOISE_MODE_MAX,
	};

	RtShadowsShaderRD trace_shader;
	RID trace_shader_version;
	RID trace_pipeline;

	RtShadowsDenoiseShaderRD denoise_shader;
	RID denoise_shader_version;
	RID denoise_pipelines[DENOISE_MODE_MAX];

	RID trace_ubo;
	RID temporal_ubo;
	RID guide_ubo;
	RID atrous_ubo;

	bool initialized = false;

	void _allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &r_rt_buffers, uint32_t p_light_count);

public:
	bool is_initialized() const { return initialized; }

	void render(
			Ref<RenderSceneBuffersRD> p_render_buffers,
			RenderBuffers &r_rt_buffers,
			const HWRTScene &p_hwrt_scene,
			const RID *p_normal_roughness_slices,
			const Projection *p_projections,
			const Transform3D &p_cam_transform,
			const LocalVector<LightDesc> &p_lights,
			const Settings &p_settings,
			const Vector2 &p_taa_jitter = Vector2(),
			bool p_flip_y = true);

	RTShadowsEffect();
	~RTShadowsEffect();
};

} // namespace RendererRD
