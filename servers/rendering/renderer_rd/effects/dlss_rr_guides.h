/**************************************************************************/
/*  dlss_rr_guides.h                                                      */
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

#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"

#if defined(STREAMLINE_ENABLED) && defined(RAYTRACING_ENABLED)
#include "servers/rendering/renderer_rd/effects/hwrt_scene.h"
#include "servers/rendering/renderer_rd/shaders/effects/dlss_rr_guides.glsl.gen.h"
#endif

#define RB_SCOPE_HYBRID_DLSS_RR SNAME("hybrid_dlss_rr")
#define RB_DLSS_RR_DIFFUSE_ALBEDO SNAME("diffuse_albedo")
#define RB_DLSS_RR_SPECULAR_ALBEDO SNAME("specular_albedo")
#define RB_DLSS_RR_NORMAL_ROUGHNESS SNAME("normal_roughness")
#define RB_DLSS_RR_SPECULAR_HIT_DIST SNAME("specular_hit_dist")

namespace RendererRD {

// Guide buffers consumed by DLSS Ray Reconstruction. Shared between the Hybrid RT
// guide generator below and Path Tracing (which populates the same buffers directly).
struct DLSSRRGuideBuffers {
	bool active = false;
	bool skip_mvec_decode = false;
	RID diffuse_albedo;
	RID specular_albedo;
	RID normal_roughness;
	RID specular_hit_dist;
};

#if defined(STREAMLINE_ENABLED) && defined(RAYTRACING_ENABLED)
class DLSSRRGuidesEffect {
	struct GuideUBO {
		float inv_projection[16] = {};
		float cam_transform[16] = {};
		int32_t screen_size[2] = {};
		uint32_t flags = 0;
		uint32_t pad0 = 0;
	};
	static_assert(sizeof(GuideUBO) == 144);

	DlssRrGuidesShaderRD shader;
	RID shader_version;
	RID pipeline;
	RID ubo;
	bool initialized = false;

	void _ensure_buffers(Ref<RenderSceneBuffersRD> p_render_buffers);

public:
	DLSSRRGuidesEffect();
	~DLSSRRGuidesEffect();

	bool is_initialized() const { return initialized; }

	void generate(
			Ref<RenderSceneBuffersRD> p_render_buffers,
			const HWRTScene &p_hwrt_scene,
			RID p_color_texture,
			RID p_depth_texture,
			RID p_normal_roughness_texture,
			RID p_rt_refl_hit_dist_texture,
			const Projection &p_projection,
			const Transform3D &p_cam_transform,
			const Vector2 &p_taa_jitter,
			bool p_flip_y,
			DLSSRRGuideBuffers &r_guides);

	static void free_buffers(Ref<RenderSceneBuffersRD> p_render_buffers);
};
#endif // STREAMLINE_ENABLED && RAYTRACING_ENABLED

} // namespace RendererRD
