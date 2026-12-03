/**************************************************************************/
/*  rt_ao.cpp                                                             */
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

#include "rt_ao.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

RTAOEffect::RTAOEffect() {
	if (!HWRTScene::is_supported()) {
		return;
	}

	RD *rd = RD::get_singleton();

	{
		Vector<String> trace_modes;
		trace_modes.push_back("");
		trace_shader.initialize(trace_modes);
		trace_shader_version = trace_shader.version_create();
		RID shader_rid = trace_shader.version_get_shader(trace_shader_version, 0);
		if (shader_rid.is_valid()) {
			trace_pipeline = rd->compute_pipeline_create(shader_rid);
		}
	}

	{
		Vector<String> denoise_modes;
		denoise_modes.push_back("\n#define MODE_TEMPORAL\n");
		denoise_modes.push_back("\n#define MODE_STORE_GUIDES\n");
		denoise_modes.push_back("\n#define MODE_ATROUS\n");
		denoise_modes.push_back("\n#define MODE_RESOLVE\n");
		denoise_shader.initialize(denoise_modes);
		denoise_shader_version = denoise_shader.version_create();
		for (int i = 0; i < DENOISE_MODE_MAX; i++) {
			RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, i);
			if (shader_rid.is_valid()) {
				denoise_pipelines[i] = rd->compute_pipeline_create(shader_rid);
			}
		}
	}

	trace_ubo = rd->uniform_buffer_create(sizeof(TraceUBO));
	temporal_ubo = rd->uniform_buffer_create(sizeof(TemporalUBO));
	guide_ubo = rd->uniform_buffer_create(sizeof(GuideUBO));
	atrous_ubo = rd->uniform_buffer_create(sizeof(AtrousUBO));
	resolve_ubo = rd->uniform_buffer_create(sizeof(ResolveUBO));

	initialized = trace_pipeline.is_valid() &&
			denoise_pipelines[DENOISE_MODE_TEMPORAL].is_valid() &&
			denoise_pipelines[DENOISE_MODE_STORE_GUIDES].is_valid() &&
			denoise_pipelines[DENOISE_MODE_ATROUS].is_valid() &&
			denoise_pipelines[DENOISE_MODE_RESOLVE].is_valid();
}

RTAOEffect::~RTAOEffect() {
	RD *rd = RD::get_singleton();
	if (!rd) {
		return;
	}

	if (trace_pipeline.is_valid()) {
		rd->free_rid(trace_pipeline);
	}
	if (trace_shader_version.is_valid()) {
		trace_shader.version_free(trace_shader_version);
	}

	for (int i = 0; i < DENOISE_MODE_MAX; i++) {
		if (denoise_pipelines[i].is_valid()) {
			rd->free_rid(denoise_pipelines[i]);
		}
	}
	if (denoise_shader_version.is_valid()) {
		denoise_shader.version_free(denoise_shader_version);
	}

	if (trace_ubo.is_valid()) {
		rd->free_rid(trace_ubo);
	}
	if (temporal_ubo.is_valid()) {
		rd->free_rid(temporal_ubo);
	}
	if (guide_ubo.is_valid()) {
		rd->free_rid(guide_ubo);
	}
	if (atrous_ubo.is_valid()) {
		rd->free_rid(atrous_ubo);
	}
	if (resolve_ubo.is_valid()) {
		rd->free_rid(resolve_ubo);
	}
}

void RTAOEffect::_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &r_rt_buffers, const Size2i &p_full_size, const Size2i &p_trace_size) {
	const uint32_t view_count = p_render_buffers->get_view_count();

	if (p_render_buffers->has_texture(RB_SCOPE_RT_AO, RB_RT_AO) &&
			(r_rt_buffers.allocated_full_size != p_full_size || r_rt_buffers.allocated_trace_size != p_trace_size || r_rt_buffers.allocated_views != view_count)) {
		p_render_buffers->clear_context(RB_SCOPE_RT_AO);
		r_rt_buffers.history_valid = false;
	}

	if (!p_render_buffers->has_texture(RB_SCOPE_RT_AO, RB_RT_AO)) {
		// Output texture: R = final AO [0, 1] (compatible with ao_buffer.r & Display SSAO), GBA = view-space bent normal * 0.5 + 0.5.
		RD::TextureFormat tf_final;
		tf_final.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
		tf_final.width = p_full_size.width;
		tf_final.height = p_full_size.height;
		tf_final.array_layers = view_count;
		tf_final.texture_type = view_count > 1 ? RD::TEXTURE_TYPE_2D_ARRAY : RD::TEXTURE_TYPE_2D;
		tf_final.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;

		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_AO, RB_RT_AO, tf_final);

		// Zero-memory swizzled grayscale view (R, R, R, 1) for Display SSAO debug draw.
		RD::TextureView tv_gray;
		tv_gray.swizzle_r = RD::TEXTURE_SWIZZLE_R;
		tv_gray.swizzle_g = RD::TEXTURE_SWIZZLE_R;
		tv_gray.swizzle_b = RD::TEXTURE_SWIZZLE_R;
		tv_gray.swizzle_a = RD::TEXTURE_SWIZZLE_ONE;
		p_render_buffers->create_texture_view(RB_SCOPE_RT_AO, RB_RT_AO, RB_RT_AO_GRAY, tv_gray);

		RD::TextureFormat tf_rgba16;
		tf_rgba16.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		tf_rgba16.width = p_trace_size.width;
		tf_rgba16.height = p_trace_size.height;
		tf_rgba16.array_layers = view_count;
		tf_rgba16.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
		tf_rgba16.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;

		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_AO, RB_RT_AO_RAW, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_AO, RB_RT_AO_HIST_A, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_AO, RB_RT_AO_HIST_B, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_AO, RB_RT_AO_MOMENTS_A, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_AO, RB_RT_AO_MOMENTS_B, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_AO, RB_RT_AO_TMP_A, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_AO, RB_RT_AO_TMP_B, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_AO, RB_RT_AO_PREV_GUIDES, tf_rgba16);

		RD::TextureFormat tf_r16 = tf_rgba16;
		tf_r16.format = RD::DATA_FORMAT_R16_SFLOAT;
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_AO, RB_RT_AO_VAR_A, tf_r16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_AO, RB_RT_AO_VAR_B, tf_r16);

		r_rt_buffers.allocated_full_size = p_full_size;
		r_rt_buffers.allocated_trace_size = p_trace_size;
		r_rt_buffers.allocated_views = view_count;
		r_rt_buffers.history_valid = false;
	}
}

void RTAOEffect::render(
		Ref<RenderSceneBuffersRD> p_render_buffers,
		RenderBuffers &r_rt_buffers,
		const HWRTScene &p_hwrt_scene,
		const RID *p_normal_roughness_slices,
		const Projection *p_projections,
		const Transform3D &p_cam_transform,
		const Settings &p_settings,
		const Vector2 &p_taa_jitter,
		bool p_flip_y) {
	if (!initialized || !p_hwrt_scene.is_valid() || p_render_buffers.is_null() || p_normal_roughness_slices == nullptr) {
		return;
	}

	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	RD *rd = RD::get_singleton();
	const Size2i full_size = p_render_buffers->get_internal_size();
	if (full_size.x <= 0 || full_size.y <= 0) {
		return;
	}

	const Size2i trace_size = p_settings.half_resolution
			? Size2i(MAX(1, full_size.x / 2), MAX(1, full_size.y / 2))
			: full_size;

	const uint32_t view_count = p_render_buffers->get_view_count();
	_allocate_buffers(p_render_buffers, r_rt_buffers, full_size, trace_size);

	RID nearest_clamp = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID linear_clamp = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	RID trace_shader_rid = trace_shader.version_get_shader(trace_shader_version, 0);
	RID scene_uniform_set = p_hwrt_scene.get_scene_uniform_set(trace_shader_rid, 0);
	RID texture_uniform_set = p_hwrt_scene.get_texture_uniform_set(trace_shader_rid, 2);
	ERR_FAIL_COND(!scene_uniform_set.is_valid() || !texture_uniform_set.is_valid());

	const StringName &hist_read_name = (r_rt_buffers.history_index == 0) ? RB_RT_AO_HIST_A : RB_RT_AO_HIST_B;
	const StringName &hist_write_name = (r_rt_buffers.history_index == 0) ? RB_RT_AO_HIST_B : RB_RT_AO_HIST_A;
	const StringName &moments_read_name = (r_rt_buffers.history_index == 0) ? RB_RT_AO_MOMENTS_A : RB_RT_AO_MOMENTS_B;
	const StringName &moments_write_name = (r_rt_buffers.history_index == 0) ? RB_RT_AO_MOMENTS_B : RB_RT_AO_MOMENTS_A;

	Projection cur_corrected_projs[RendererSceneRender::MAX_RENDER_VIEWS];
	Projection cur_inv_projs[RendererSceneRender::MAX_RENDER_VIEWS];
	Projection reprojections[RendererSceneRender::MAX_RENDER_VIEWS];
	Projection prev_inv_projs[RendererSceneRender::MAX_RENDER_VIEWS];

	for (uint32_t v = 0; v < view_count; v++) {
		Projection correction;
		correction.set_depth_correction(p_flip_y);
		correction.add_jitter_offset(p_taa_jitter);
		cur_corrected_projs[v] = correction * p_projections[v];
		cur_inv_projs[v] = cur_corrected_projs[v].inverse();
		if (r_rt_buffers.history_valid) {
			prev_inv_projs[v] = r_rt_buffers.prev_projections[v].inverse();
			Projection prev_view_proj = r_rt_buffers.prev_projections[v] * Projection(r_rt_buffers.prev_cam_transform.affine_inverse());
			reprojections[v] = prev_view_proj * Projection(p_cam_transform) * cur_inv_projs[v];
		}
	}

	const uint32_t denoise_iters = MIN(p_settings.denoise_iterations, 5u);

	rd->draw_command_begin_label("Ray Traced Ambient Occlusion");

	for (uint32_t v = 0; v < view_count; v++) {
		RID depth_tex = p_render_buffers->get_depth_texture(v);
		RID normal_tex = p_normal_roughness_slices[v];
		if (!depth_tex.is_valid() || !normal_tex.is_valid()) {
			continue;
		}

		RID raw_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_AO, RB_RT_AO_RAW, v, 0);
		RID final_slice = (view_count > 1)
				? p_render_buffers->get_texture_slice(RB_SCOPE_RT_AO, RB_RT_AO, v, 0)
				: p_render_buffers->get_texture(RB_SCOPE_RT_AO, RB_RT_AO);
		RID hist_read_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_AO, hist_read_name, v, 0);
		RID hist_write_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_AO, hist_write_name, v, 0);
		RID moments_read_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_AO, moments_read_name, v, 0);
		RID moments_write_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_AO, moments_write_name, v, 0);
		RID tmp_a_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_AO, RB_RT_AO_TMP_A, v, 0);
		RID tmp_b_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_AO, RB_RT_AO_TMP_B, v, 0);
		RID var_a_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_AO, RB_RT_AO_VAR_A, v, 0);
		RID var_b_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_AO, RB_RT_AO_VAR_B, v, 0);
		RID prev_guides_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_AO, RB_RT_AO_PREV_GUIDES, v, 0);

		// 1. Cosine-Weighted Hemisphere Ray Query Trace (AO Visibility + World-Space Bent Normal)
		{
			TraceUBO ubo = {};
			MaterialStorage::store_camera(cur_inv_projs[v], ubo.inv_projection);
			MaterialStorage::store_transform(p_cam_transform, ubo.cam_transform);
			ubo.trace_size[0] = trace_size.x;
			ubo.trace_size[1] = trace_size.y;
			ubo.full_size[0] = full_size.x;
			ubo.full_size[1] = full_size.y;
			ubo.radius = MAX(p_settings.radius, 0.05f);
			ubo.horizon = CLAMP(p_settings.horizon, 0.0f, 0.5f);
			ubo.normal_bias = CLAMP(p_settings.normal_bias, 0.0001f, 0.02f);
			ubo.falloff = CLAMP(p_settings.falloff, 0.0f, 4.0f);
			ubo.sample_count = CLAMP(p_settings.samples_per_pixel, 1u, 8u);
			ubo.frame_index = r_rt_buffers.frame_index;
			ubo.flags = (p_settings.half_resolution ? (1u << 0) : 0u) | (p_settings.alpha_test ? (1u << 1) : 0u);

			rd->buffer_update(trace_ubo, 0, sizeof(TraceUBO), &ubo);

			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, depth_tex }));
			RD::Uniform u_normal(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, normal_tex }));
			RD::Uniform u_out(RD::UNIFORM_TYPE_IMAGE, 2, raw_slice);
			RD::Uniform u_params(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 3, trace_ubo);

			RID pass_uniform_set = uniform_set_cache->get_cache(trace_shader_rid, 1, u_depth, u_normal, u_out, u_params);

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, trace_pipeline);
			rd->compute_list_bind_uniform_set(cl, scene_uniform_set, 0);
			rd->compute_list_bind_uniform_set(cl, pass_uniform_set, 1);
			rd->compute_list_bind_uniform_set(cl, texture_uniform_set, 2);
			rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
			rd->compute_list_end();
		}

		RID filtered_slice = raw_slice;
		if (!p_settings.skip_denoise) {
			// 2. SVGF Temporal Accumulation + Variance Estimation (output into tmp_a_slice + var_a_slice)
			{
				TemporalUBO tubo = {};
				MaterialStorage::store_camera(cur_inv_projs[v], tubo.inv_projection);
				MaterialStorage::store_camera(reprojections[v], tubo.reprojection);
				MaterialStorage::store_camera(prev_inv_projs[v], tubo.prev_inv_projection);
				MaterialStorage::store_transform(p_cam_transform, tubo.cam_transform);
				tubo.trace_size[0] = trace_size.x;
				tubo.trace_size[1] = trace_size.y;
				tubo.full_size[0] = full_size.x;
				tubo.full_size[1] = full_size.y;
				tubo.history_valid = r_rt_buffers.history_valid ? 1u : 0u;
				tubo.max_history_weight = 24.0f;
				tubo.half_res = p_settings.half_resolution ? 1u : 0u;

				rd->buffer_update(temporal_ubo, 0, sizeof(TemporalUBO), &tubo);

				RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_TEMPORAL);
				RD::Uniform u_cur(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, raw_slice }));
				RD::Uniform u_hist(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ linear_clamp, hist_read_slice }));
				RD::Uniform u_prev_m(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp, moments_read_slice }));
				RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ nearest_clamp, depth_tex }));
				RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ nearest_clamp, normal_tex }));
				RD::Uniform u_prev_g(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_clamp, prev_guides_slice }));
				RD::Uniform u_out_hist(RD::UNIFORM_TYPE_IMAGE, 6, hist_write_slice);
				RD::Uniform u_out_m(RD::UNIFORM_TYPE_IMAGE, 7, moments_write_slice);
				RD::Uniform u_out_seed(RD::UNIFORM_TYPE_IMAGE, 8, tmp_a_slice);
				RD::Uniform u_out_var(RD::UNIFORM_TYPE_IMAGE, 9, var_a_slice);
				RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 10, temporal_ubo);

				RID uset = uniform_set_cache->get_cache(shader_rid, 0, u_cur, u_hist, u_prev_m, u_depth, u_norm, u_prev_g, u_out_hist, u_out_m, u_out_seed, u_out_var, u_ubo);
				RD::ComputeListID cl = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_TEMPORAL]);
				rd->compute_list_bind_uniform_set(cl, uset, 0);
				rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
				rd->compute_list_end();
			}

			// 3. Variance-Guided Coarse-to-Fine À-Trous Edge-Preserving Filter
			filtered_slice = tmp_a_slice;
			if (denoise_iters > 0) {
				AtrousUBO aubo = {};
				MaterialStorage::store_camera(cur_inv_projs[v], aubo.inv_projection);
				aubo.trace_size[0] = trace_size.x;
				aubo.trace_size[1] = trace_size.y;
				aubo.full_size[0] = full_size.x;
				aubo.full_size[1] = full_size.y;
				aubo.half_res = p_settings.half_resolution ? 1u : 0u;
				rd->buffer_update(atrous_ubo, 0, sizeof(AtrousUBO), &aubo);

				struct AtrousPassPC {
					int32_t step_size;
					float phi_ao;
					uint32_t pass_flags;
					uint32_t pad0;
				};

				RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_ATROUS);
				for (uint32_t pass = 0; pass < denoise_iters; pass++) {
					RID src_tex = (pass % 2 == 0) ? tmp_a_slice : tmp_b_slice;
					RID dst_img = (pass % 2 == 0) ? tmp_b_slice : tmp_a_slice;
					RID src_var = (pass % 2 == 0) ? var_a_slice : var_b_slice;
					RID dst_var = (pass % 2 == 0) ? var_b_slice : var_a_slice;

					AtrousPassPC pc = {
						1 << (denoise_iters - 1u - pass),
						Math::lerp(3.0f, 1.8f, float(pass) / float(MAX(1u, denoise_iters - 1u))),
						0u,
						0u,
					};

					RD::Uniform u_in(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, src_tex }));
					RD::Uniform u_in_var(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, src_var }));
					RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ nearest_clamp, depth_tex }));
					RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ nearest_clamp, normal_tex }));
					RD::Uniform u_out(RD::UNIFORM_TYPE_IMAGE, 4, dst_img);
					RD::Uniform u_out_var(RD::UNIFORM_TYPE_IMAGE, 5, dst_var);
					RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 6, atrous_ubo);

					RID uset = uniform_set_cache->get_cache(shader_rid, 0, u_in, u_in_var, u_depth, u_norm, u_out, u_out_var, u_ubo);
					RD::ComputeListID cl = rd->compute_list_begin();
					rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_ATROUS]);
					rd->compute_list_bind_uniform_set(cl, uset, 0);
					rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
					rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
					rd->compute_list_end();

					filtered_slice = dst_img;
				}
			}
		}

		// 4. Full-Resolution Bilateral Upsample & Intensity/Power + Bent Normal Resolve to RGBA8_UNORM ao_buffer
		{
			ResolveUBO rubo = {};
			MaterialStorage::store_camera(cur_inv_projs[v], rubo.inv_projection);
			MaterialStorage::store_transform(p_cam_transform, rubo.cam_transform);
			rubo.trace_size[0] = trace_size.x;
			rubo.trace_size[1] = trace_size.y;
			rubo.full_size[0] = full_size.x;
			rubo.full_size[1] = full_size.y;
			rubo.intensity = p_settings.intensity;
			rubo.power = p_settings.power;
			rubo.half_res = p_settings.half_resolution ? 1u : 0u;

			rd->buffer_update(resolve_ubo, 0, sizeof(ResolveUBO), &rubo);

			RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_RESOLVE);
			RD::Uniform u_in(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, filtered_slice }));
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, depth_tex }));
			RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ nearest_clamp, normal_tex }));
			RD::Uniform u_out(RD::UNIFORM_TYPE_IMAGE, 3, final_slice);
			RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 4, resolve_ubo);

			RID uset = uniform_set_cache->get_cache(shader_rid, 0, u_in, u_depth, u_norm, u_out, u_ubo);
			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_RESOLVE]);
			rd->compute_list_bind_uniform_set(cl, uset, 0);
			rd->compute_list_dispatch_threads(cl, full_size.x, full_size.y, 1);
			rd->compute_list_end();
		}

		// 5. Store Normal/Depth Guides for Next Frame's Reprojection
		if (!p_settings.skip_denoise) {
			GuideUBO gubo = {};
			MaterialStorage::store_camera(cur_inv_projs[v], gubo.inv_projection);
			MaterialStorage::store_transform(p_cam_transform, gubo.cam_transform);
			gubo.trace_size[0] = trace_size.x;
			gubo.trace_size[1] = trace_size.y;
			gubo.full_size[0] = full_size.x;
			gubo.full_size[1] = full_size.y;
			gubo.half_res = p_settings.half_resolution ? 1u : 0u;

			rd->buffer_update(guide_ubo, 0, sizeof(GuideUBO), &gubo);

			RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_STORE_GUIDES);
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, depth_tex }));
			RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, normal_tex }));
			RD::Uniform u_out(RD::UNIFORM_TYPE_IMAGE, 2, prev_guides_slice);
			RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 3, guide_ubo);

			RID uset = uniform_set_cache->get_cache(shader_rid, 0, u_depth, u_norm, u_out, u_ubo);
			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_STORE_GUIDES]);
			rd->compute_list_bind_uniform_set(cl, uset, 0);
			rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
			rd->compute_list_end();
		}
	}

	rd->draw_command_end_label();

	if (!p_settings.skip_denoise) {
		for (uint32_t v = 0; v < view_count; v++) {
			r_rt_buffers.prev_projections[v] = cur_corrected_projs[v];
		}
		r_rt_buffers.prev_cam_transform = p_cam_transform;
		r_rt_buffers.history_index = 1u - r_rt_buffers.history_index;
		r_rt_buffers.history_valid = true;
	} else {
		r_rt_buffers.history_valid = false;
	}
	r_rt_buffers.frame_index++;
}
