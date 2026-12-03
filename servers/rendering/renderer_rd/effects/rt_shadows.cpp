/**************************************************************************/
/*  rt_shadows.cpp                                                        */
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

#include "rt_shadows.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

RTShadowsEffect::RTShadowsEffect() {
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

	initialized = trace_pipeline.is_valid() &&
			denoise_pipelines[DENOISE_MODE_TEMPORAL].is_valid() &&
			denoise_pipelines[DENOISE_MODE_STORE_GUIDES].is_valid() &&
			denoise_pipelines[DENOISE_MODE_ATROUS].is_valid();
}

RTShadowsEffect::~RTShadowsEffect() {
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
}

void RTShadowsEffect::_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &r_rt_buffers, uint32_t p_light_count) {
	const uint32_t view_count = p_render_buffers->get_view_count();
	const uint32_t layers = MAX(p_light_count, 1u) * view_count;
	const Size2i size = p_render_buffers->get_internal_size();

	if (p_render_buffers->has_texture(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS) && r_rt_buffers.allocated_layers != layers) {
		p_render_buffers->clear_context(RB_SCOPE_RT_SHADOWS);
		r_rt_buffers.history_valid = false;
	}

	if (!p_render_buffers->has_texture(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS)) {
		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		tf.width = size.width;
		tf.height = size.height;
		tf.array_layers = layers;
		tf.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;

		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS, tf);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS_RAW, tf);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS_HIST_A, tf);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS_HIST_B, tf);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS_TMP, tf);

		RD::TextureFormat tf_moments = tf;
		tf_moments.format = RD::DATA_FORMAT_R16G16_SFLOAT;
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS_MOMENTS_A, tf_moments);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS_MOMENTS_B, tf_moments);

		RD::TextureFormat tf_guides = tf;
		tf_guides.array_layers = view_count;
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS_PREV_GUIDES, tf_guides);

		r_rt_buffers.allocated_layers = layers;
		r_rt_buffers.history_valid = false;
	}
}

void RTShadowsEffect::render(
		Ref<RenderSceneBuffersRD> p_render_buffers,
		RenderBuffers &r_rt_buffers,
		const HWRTScene &p_hwrt_scene,
		const RID *p_normal_roughness_slices,
		const Projection *p_projections,
		const Transform3D &p_cam_transform,
		const LocalVector<LightDesc> &p_lights,
		const Settings &p_settings,
		const Vector2 &p_taa_jitter,
		bool p_flip_y) {
	if (!initialized || !p_hwrt_scene.is_valid() || p_render_buffers.is_null() || p_lights.is_empty()) {
		return;
	}

	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	RD *rd = RD::get_singleton();
	const Size2i screen_size = p_render_buffers->get_internal_size();
	if (screen_size.x <= 0 || screen_size.y <= 0) {
		return;
	}

	const uint32_t view_count = p_render_buffers->get_view_count();
	_allocate_buffers(p_render_buffers, r_rt_buffers, p_lights.size());

	// Invalidate temporal history if the ordered set of active RT lights or their soft-shadow modes changed.
	uint64_t lights_hash = 14695981039346656037ULL;
	for (uint32_t i = 0; i < p_lights.size(); i++) {
		lights_hash ^= p_lights[i].light_id;
		lights_hash *= 1099511628211ULL;
		lights_hash ^= uint64_t(p_lights[i].soft_shadow ? 1u : 0u);
		lights_hash *= 1099511628211ULL;
	}
	if (r_rt_buffers.prev_lights_hash != lights_hash) {
		r_rt_buffers.history_valid = false;
		r_rt_buffers.prev_lights_hash = lights_hash;
	}

	RID nearest_clamp = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID linear_clamp = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	RID trace_shader_rid = trace_shader.version_get_shader(trace_shader_version, 0);
	RID scene_uniform_set = p_hwrt_scene.get_scene_uniform_set(trace_shader_rid, 0);
	RID texture_uniform_set = p_hwrt_scene.get_texture_uniform_set(trace_shader_rid, 2);
	ERR_FAIL_COND(!scene_uniform_set.is_valid() || !texture_uniform_set.is_valid());

	const StringName &hist_read_name = (r_rt_buffers.history_index == 0) ? RB_RT_SHADOWS_HIST_A : RB_RT_SHADOWS_HIST_B;
	const StringName &hist_write_name = (r_rt_buffers.history_index == 0) ? RB_RT_SHADOWS_HIST_B : RB_RT_SHADOWS_HIST_A;
	const StringName &moments_read_name = (r_rt_buffers.history_index == 0) ? RB_RT_SHADOWS_MOMENTS_A : RB_RT_SHADOWS_MOMENTS_B;
	const StringName &moments_write_name = (r_rt_buffers.history_index == 0) ? RB_RT_SHADOWS_MOMENTS_B : RB_RT_SHADOWS_MOMENTS_A;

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
			reprojections[v] = r_rt_buffers.prev_projections[v] * Projection(r_rt_buffers.prev_cam_transform.affine_inverse()) * Projection(p_cam_transform) * cur_inv_projs[v];
		}
	}

	bool any_soft_shadow = false;
	rd->draw_command_begin_label("RT Shadows");

	for (uint32_t li = 0; li < p_lights.size(); li++) {
		const LightDesc &light = p_lights[li];
		const bool run_denoise = light.soft_shadow && !p_settings.skip_denoise;
		if (run_denoise) {
			any_soft_shadow = true;
		}

		for (uint32_t v = 0; v < view_count; v++) {
			const uint32_t slice = (view_count > 1) ? (light.layer_index * view_count + v) : light.layer_index;
			RID depth_tex = p_render_buffers->get_depth_texture(v);
			RID normal_tex = p_normal_roughness_slices[v];
			if (!depth_tex.is_valid() || !normal_tex.is_valid()) {
				continue;
			}

			RID final_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS, slice, 0);
			RID trace_target = run_denoise
					? p_render_buffers->get_texture_slice(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS_RAW, slice, 0)
					: final_slice;

			// 1. Ray Query Shadow Trace
			{
				TraceUBO ubo = {};
				MaterialStorage::store_camera(cur_inv_projs[v], ubo.inv_projection);
				MaterialStorage::store_transform(p_cam_transform, ubo.cam_transform);

				ubo.light_pos_or_dir[0] = light.world_pos_or_dir.x;
				ubo.light_pos_or_dir[1] = light.world_pos_or_dir.y;
				ubo.light_pos_or_dir[2] = light.world_pos_or_dir.z;
				ubo.light_pos_or_dir[3] = 0.0f;

				ubo.light_dir_spot[0] = light.world_forward_dir.x;
				ubo.light_dir_spot[1] = light.world_forward_dir.y;
				ubo.light_dir_spot[2] = light.world_forward_dir.z;
				ubo.light_dir_spot[3] = light.cos_spot_angle;

				ubo.light_area_u[0] = light.area_u.x;
				ubo.light_area_u[1] = light.area_u.y;
				ubo.light_area_u[2] = light.area_u.z;
				ubo.light_area_u[3] = light.range;

				ubo.light_area_v[0] = light.area_v.x;
				ubo.light_area_v[1] = light.area_v.y;
				ubo.light_area_v[2] = light.area_v.z;
				ubo.light_area_v[3] = light.radius_or_tan_half_angle;

				ubo.screen_size[0] = screen_size.x;
				ubo.screen_size[1] = screen_size.y;
				ubo.light_type = uint32_t(light.type);
				ubo.flags = 0;
				if (p_settings.colored_translucent_shadows) {
					ubo.flags |= (1u << 0);
				}
				if (p_projections[v].is_orthogonal()) {
					ubo.flags |= (1u << 1);
				}
				ubo.sample_count = light.soft_shadow ? MAX(p_settings.soft_shadow_samples, 1u) : 1u;
				ubo.max_translucent_bounces = p_settings.max_translucent_bounces;
				ubo.frame_index = r_rt_buffers.frame_index;
				ubo.normal_bias = p_settings.normal_bias;

				rd->buffer_update(trace_ubo, 0, sizeof(TraceUBO), &ubo);

				RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, depth_tex }));
				RD::Uniform u_normal(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, normal_tex }));
				RD::Uniform u_output(RD::UNIFORM_TYPE_IMAGE, 2, trace_target);
				RD::Uniform u_params(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 3, trace_ubo);

				RID pass_uniform_set = uniform_set_cache->get_cache(trace_shader_rid, 1, u_depth, u_normal, u_output, u_params);

				RD::ComputeListID cl = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(cl, trace_pipeline);
				rd->compute_list_bind_uniform_set(cl, scene_uniform_set, 0);
				rd->compute_list_bind_uniform_set(cl, pass_uniform_set, 1);
				rd->compute_list_bind_uniform_set(cl, texture_uniform_set, 2);
				rd->compute_list_dispatch_threads(cl, screen_size.x, screen_size.y, 1);
				rd->compute_list_end();
			}

			// 2. Variance-Guided Spatiotemporal Denoising (SVGF/SIGMA-style, bypassed when an external denoiser such as DLSS-RR is active)
			if (run_denoise) {
				RID hist_read_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_SHADOWS, hist_read_name, slice, 0);
				RID hist_write_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_SHADOWS, hist_write_name, slice, 0);
				RID moments_read_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_SHADOWS, moments_read_name, slice, 0);
				RID moments_write_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_SHADOWS, moments_write_name, slice, 0);
				RID tmp_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS_TMP, slice, 0);
				RID prev_guides_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS_PREV_GUIDES, v, 0);

				// 2a. Temporal accumulation + 5x5 bilateral variance clamping + moment tracking -> seeds tmp_slice (.a = variance)
				{
					TemporalUBO tubo = {};
					MaterialStorage::store_camera(cur_inv_projs[v], tubo.inv_projection);
					MaterialStorage::store_camera(reprojections[v], tubo.reprojection);
					MaterialStorage::store_camera(prev_inv_projs[v], tubo.prev_inv_projection);
					MaterialStorage::store_transform(p_cam_transform, tubo.cam_transform);
					tubo.screen_size[0] = screen_size.x;
					tubo.screen_size[1] = screen_size.y;
					tubo.history_valid = r_rt_buffers.history_valid ? 1u : 0u;
					tubo.max_history_weight = 28.0f;

					rd->buffer_update(temporal_ubo, 0, sizeof(TemporalUBO), &tubo);

					RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_TEMPORAL);
					RD::Uniform u_cur(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, trace_target }));
					RD::Uniform u_hist(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ linear_clamp, hist_read_slice }));
					RD::Uniform u_prev_m(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp, moments_read_slice }));
					RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ nearest_clamp, depth_tex }));
					RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ nearest_clamp, normal_tex }));
					RD::Uniform u_prev_g(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_clamp, prev_guides_slice }));
					RD::Uniform u_out_hist(RD::UNIFORM_TYPE_IMAGE, 6, hist_write_slice);
					RD::Uniform u_out_m(RD::UNIFORM_TYPE_IMAGE, 7, moments_write_slice);
					RD::Uniform u_out_seed(RD::UNIFORM_TYPE_IMAGE, 8, tmp_slice);
					RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 9, temporal_ubo);

					RID uset = uniform_set_cache->get_cache(shader_rid, 0, u_cur, u_hist, u_prev_m, u_depth, u_norm, u_prev_g, u_out_hist, u_out_m, u_out_seed, u_ubo);
					RD::ComputeListID cl = rd->compute_list_begin();
					rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_TEMPORAL]);
					rd->compute_list_bind_uniform_set(cl, uset, 0);
					rd->compute_list_dispatch_threads(cl, screen_size.x, screen_size.y, 1);
					rd->compute_list_end();
				}

				// 2b. Variance-guided plane-distance Edge-Stopping À-Trous filter (3 coarse-to-fine passes: step 4, 2, 1)
				// Running coarse-to-fine lets the final step-1 pass clean up any sparse-tap grid from step 4.
				// Pass 0: tmp -> final, Pass 1: final -> tmp, Pass 2: tmp -> final
				AtrousUBO aubo = {};
				MaterialStorage::store_camera(cur_inv_projs[v], aubo.inv_projection);
				aubo.screen_size[0] = screen_size.x;
				aubo.screen_size[1] = screen_size.y;
				rd->buffer_update(atrous_ubo, 0, sizeof(AtrousUBO), &aubo);

				struct AtrousPassPC {
					int32_t step_size;
					float phi_color;
					uint32_t pass_flags;
					uint32_t pad0;
				};

				RID atrous_shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_ATROUS);
				const int32_t steps[3] = { 4, 2, 1 };
				const float phis[3] = { 4.0f, 3.0f, 2.0f };

				for (int p = 0; p < 3; p++) {
					RID src_tex = (p % 2 == 0) ? tmp_slice : final_slice;
					RID dst_tex = (p % 2 == 0) ? final_slice : tmp_slice;
					AtrousPassPC pc = { steps[p], phis[p], 0u, 0u };

					RD::Uniform u_in(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, src_tex }));
					RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, depth_tex }));
					RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ nearest_clamp, normal_tex }));
					RD::Uniform u_out(RD::UNIFORM_TYPE_IMAGE, 3, dst_tex);
					RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 4, atrous_ubo);

					RID uset = uniform_set_cache->get_cache(atrous_shader_rid, 0, u_in, u_depth, u_norm, u_out, u_ubo);
					RD::ComputeListID cl = rd->compute_list_begin();
					rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_ATROUS]);
					rd->compute_list_bind_uniform_set(cl, uset, 0);
					rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
					rd->compute_list_dispatch_threads(cl, screen_size.x, screen_size.y, 1);
					rd->compute_list_end();
				}
			}
		}
	}

	// 3. Store world-space normal + linear depth guides for next frame's temporal reprojection.
	if (any_soft_shadow) {
		RID guide_shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_STORE_GUIDES);
		for (uint32_t v = 0; v < view_count; v++) {
			RID depth_tex = p_render_buffers->get_depth_texture(v);
			RID normal_tex = p_normal_roughness_slices[v];
			if (!depth_tex.is_valid() || !normal_tex.is_valid()) {
				continue;
			}
			RID prev_guides_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_SHADOWS, RB_RT_SHADOWS_PREV_GUIDES, v, 0);

			GuideUBO gubo = {};
			MaterialStorage::store_camera(cur_inv_projs[v], gubo.inv_projection);
			MaterialStorage::store_transform(p_cam_transform, gubo.cam_transform);
			gubo.screen_size[0] = screen_size.x;
			gubo.screen_size[1] = screen_size.y;
			rd->buffer_update(guide_ubo, 0, sizeof(GuideUBO), &gubo);

			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, depth_tex }));
			RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, normal_tex }));
			RD::Uniform u_out(RD::UNIFORM_TYPE_IMAGE, 2, prev_guides_slice);
			RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 3, guide_ubo);

			RID uset = uniform_set_cache->get_cache(guide_shader_rid, 0, u_depth, u_norm, u_out, u_ubo);
			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_STORE_GUIDES]);
			rd->compute_list_bind_uniform_set(cl, uset, 0);
			rd->compute_list_dispatch_threads(cl, screen_size.x, screen_size.y, 1);
			rd->compute_list_end();
		}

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
	rd->draw_command_end_label();
}
