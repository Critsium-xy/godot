/**************************************************************************/
/*  rt_reflections.cpp                                                    */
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

#include "rt_reflections.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

RTReflectionsEffect::RTReflectionsEffect() {
	if (!HWRTScene::is_supported()) {
		return;
	}

	RD *rd = RD::get_singleton();

	{
		Vector<String> trace_modes;
		trace_modes.push_back("\n#define MODE_OCTMAP_2D\n");
		trace_modes.push_back("\n#define MODE_OCTMAP_ARRAY\n");
		String defines = "\n#define RT_REFL_MAX_LIGHTS " + itos(MAX_REFLECTION_LIGHTS) + "\n";
		trace_shader.initialize(trace_modes, defines);
		trace_shader_version = trace_shader.version_create();
		for (int i = 0; i < TRACE_MODE_MAX; i++) {
			RID shader_rid = trace_shader.version_get_shader(trace_shader_version, i);
			if (shader_rid.is_valid()) {
				trace_pipelines[i] = rd->compute_pipeline_create(shader_rid);
			}
		}
	}

	{
		Vector<String> denoise_modes;
		denoise_modes.push_back("\n#define MODE_TEMPORAL\n");
		denoise_modes.push_back("\n#define MODE_STORE_GUIDES\n");
		denoise_modes.push_back("\n#define MODE_ATROUS\n");
		denoise_modes.push_back("\n#define MODE_UPSAMPLE\n");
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
	upsample_ubo = rd->uniform_buffer_create(sizeof(UpsampleUBO));
	{
		Vector<uint8_t> zero_buf;
		zero_buf.resize(16);
		memset(zero_buf.ptrw(), 0, zero_buf.size());
		dummy_sharc_buffer = rd->storage_buffer_create(16, zero_buf);
	}

	initialized = trace_pipelines[TRACE_MODE_OCTMAP_2D].is_valid() &&
			trace_pipelines[TRACE_MODE_OCTMAP_ARRAY].is_valid() &&
			denoise_pipelines[DENOISE_MODE_TEMPORAL].is_valid() &&
			denoise_pipelines[DENOISE_MODE_STORE_GUIDES].is_valid() &&
			denoise_pipelines[DENOISE_MODE_ATROUS].is_valid() &&
			denoise_pipelines[DENOISE_MODE_UPSAMPLE].is_valid();
}

RTReflectionsEffect::~RTReflectionsEffect() {
	RD *rd = RD::get_singleton();
	if (!rd) {
		return;
	}

	for (int i = 0; i < TRACE_MODE_MAX; i++) {
		if (trace_pipelines[i].is_valid()) {
			rd->free_rid(trace_pipelines[i]);
		}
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
	if (upsample_ubo.is_valid()) {
		rd->free_rid(upsample_ubo);
	}
	if (dummy_sharc_buffer.is_valid()) {
		rd->free_rid(dummy_sharc_buffer);
	}
}

void RTReflectionsEffect::_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, const StringName &p_rb_scope, RenderBuffers &r_rt_buffers, const Size2i &p_trace_size, const Size2i &p_output_size) {
	const uint32_t view_count = p_render_buffers->get_view_count();

	if (p_render_buffers->has_texture(p_rb_scope, RB_RT_REFLECTIONS) &&
			(r_rt_buffers.allocated_size != p_trace_size || r_rt_buffers.allocated_output_size != p_output_size || r_rt_buffers.allocated_views != view_count)) {
		p_render_buffers->clear_context(p_rb_scope);
		r_rt_buffers.history_valid = false;
	}

	if (!p_render_buffers->has_texture(p_rb_scope, RB_RT_REFLECTIONS)) {
		// Output texture type must match Forward+ binding: TEXTURE_TYPE_2D for mono, TEXTURE_TYPE_2D_ARRAY for multiview.
		RD::TextureFormat tf_final;
		tf_final.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		tf_final.width = p_output_size.width;
		tf_final.height = p_output_size.height;
		tf_final.array_layers = view_count;
		tf_final.texture_type = view_count > 1 ? RD::TEXTURE_TYPE_2D_ARRAY : RD::TEXTURE_TYPE_2D;
		tf_final.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;

		p_render_buffers->create_texture_from_format(p_rb_scope, RB_RT_REFLECTIONS, tf_final);

		RD::TextureFormat tf_arr = tf_final;
		tf_arr.width = p_trace_size.width;
		tf_arr.height = p_trace_size.height;
		tf_arr.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
		p_render_buffers->create_texture_from_format(p_rb_scope, RB_RT_REFLECTIONS_RAW, tf_arr);
		p_render_buffers->create_texture_from_format(p_rb_scope, RB_RT_REFLECTIONS_HIST_A, tf_arr);
		p_render_buffers->create_texture_from_format(p_rb_scope, RB_RT_REFLECTIONS_HIST_B, tf_arr);
		p_render_buffers->create_texture_from_format(p_rb_scope, RB_RT_REFLECTIONS_TMP, tf_arr);
		p_render_buffers->create_texture_from_format(p_rb_scope, RB_RT_REFLECTIONS_PREV_GUIDES, tf_arr);

		RD::TextureFormat tf_hit = tf_arr;
		tf_hit.format = RD::DATA_FORMAT_R16_SFLOAT;
		p_render_buffers->create_texture_from_format(p_rb_scope, RB_RT_REFLECTIONS_HIT_DIST, tf_hit);

		RD::TextureFormat tf_moments = tf_arr;
		tf_moments.format = RD::DATA_FORMAT_R16G16_SFLOAT;
		p_render_buffers->create_texture_from_format(p_rb_scope, RB_RT_REFLECTIONS_MOMENTS_A, tf_moments);
		p_render_buffers->create_texture_from_format(p_rb_scope, RB_RT_REFLECTIONS_MOMENTS_B, tf_moments);

		r_rt_buffers.allocated_size = p_trace_size;
		r_rt_buffers.allocated_output_size = p_output_size;
		r_rt_buffers.allocated_views = view_count;
		r_rt_buffers.history_valid = false;
	}
}

void RTReflectionsEffect::render(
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
		const Vector2 &p_taa_jitter,
		bool p_flip_y) {
	if (!initialized || !p_hwrt_scene.is_valid() || p_render_buffers.is_null() || p_depth_slices == nullptr || p_normal_roughness_slices == nullptr) {
		return;
	}

	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	ERR_FAIL_NULL(texture_storage);

	RD *rd = RD::get_singleton();
	const Size2i full_size = p_render_buffers->get_internal_size();
	if (full_size.x <= 0 || full_size.y <= 0) {
		return;
	}

	const Size2i trace_size = p_settings.half_resolution
			? Size2i(MAX(1, full_size.x / 2), MAX(1, full_size.y / 2))
			: full_size;
	const bool use_bilateral_upsample = p_settings.half_resolution && p_settings.bilateral_upsample && !p_settings.skip_denoise;
	const Size2i output_size = use_bilateral_upsample ? full_size : trace_size;

	const uint32_t view_count = p_render_buffers->get_view_count();
	_allocate_buffers(p_render_buffers, p_rb_scope, r_rt_buffers, trace_size, output_size);

	RID nearest_clamp = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID linear_clamp = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID linear_mip_clamp = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID default_black_2d = texture_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);

	const TraceMode trace_mode = p_env.radiance_is_array ? TRACE_MODE_OCTMAP_ARRAY : TRACE_MODE_OCTMAP_2D;
	RID trace_shader_rid = trace_shader.version_get_shader(trace_shader_version, trace_mode);
	RID scene_uniform_set = p_hwrt_scene.get_scene_uniform_set(trace_shader_rid, 0);
	RID texture_uniform_set = p_hwrt_scene.get_texture_uniform_set(trace_shader_rid, 2);
	ERR_FAIL_COND(!scene_uniform_set.is_valid() || !texture_uniform_set.is_valid());

	RID radiance_tex = p_env.radiance_texture;
	if (!radiance_tex.is_valid()) {
		radiance_tex = texture_storage->texture_rd_get_default(p_env.radiance_is_array ? TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK : TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	}

	const StringName &hist_read_name = (r_rt_buffers.history_index == 0) ? RB_RT_REFLECTIONS_HIST_A : RB_RT_REFLECTIONS_HIST_B;
	const StringName &hist_write_name = (r_rt_buffers.history_index == 0) ? RB_RT_REFLECTIONS_HIST_B : RB_RT_REFLECTIONS_HIST_A;
	const StringName &moments_read_name = (r_rt_buffers.history_index == 0) ? RB_RT_REFLECTIONS_MOMENTS_A : RB_RT_REFLECTIONS_MOMENTS_B;
	const StringName &moments_write_name = (r_rt_buffers.history_index == 0) ? RB_RT_REFLECTIONS_MOMENTS_B : RB_RT_REFLECTIONS_MOMENTS_A;

	Projection cur_corrected_projs[RendererSceneRender::MAX_RENDER_VIEWS];
	Projection cur_inv_projs[RendererSceneRender::MAX_RENDER_VIEWS];
	Projection reprojections[RendererSceneRender::MAX_RENDER_VIEWS];
	Projection prev_view_projs[RendererSceneRender::MAX_RENDER_VIEWS];
	Projection prev_inv_projs[RendererSceneRender::MAX_RENDER_VIEWS];

	for (uint32_t v = 0; v < view_count; v++) {
		Projection correction;
		correction.set_depth_correction(p_flip_y);
		correction.add_jitter_offset(p_taa_jitter);
		cur_corrected_projs[v] = correction * p_projections[v];
		cur_inv_projs[v] = cur_corrected_projs[v].inverse();
		if (r_rt_buffers.history_valid) {
			prev_inv_projs[v] = r_rt_buffers.prev_projections[v].inverse();
			prev_view_projs[v] = r_rt_buffers.prev_projections[v] * Projection(r_rt_buffers.prev_cam_transform.affine_inverse());
			reprojections[v] = prev_view_projs[v] * Projection(p_cam_transform) * cur_inv_projs[v];
		}
	}

	const uint32_t light_count = MIN(p_lights.size(), MAX_REFLECTION_LIGHTS);

	if (p_trace_opaque_only) {
		rd->draw_command_begin_label("RT Reflections (Transparent)");
	} else {
		rd->draw_command_begin_label("RT Reflections (Opaque)");
	}

	for (uint32_t v = 0; v < view_count; v++) {
		RID depth_tex = p_depth_slices[v];
		RID normal_tex = p_normal_roughness_slices[v];
		if (!depth_tex.is_valid() || !normal_tex.is_valid()) {
			continue;
		}
		RID occluder_depth_tex = (p_occluder_depth_slices != nullptr && p_occluder_depth_slices[v].is_valid()) ? p_occluder_depth_slices[v] : RID();
		RID ssr_tex = (p_settings.hybrid_ssr && p_ssr_slices != nullptr && p_ssr_slices[v].is_valid()) ? p_ssr_slices[v] : RID();

		RID raw_slice = p_render_buffers->get_texture_slice(p_rb_scope, RB_RT_REFLECTIONS_RAW, v, 0);
		RID hit_dist_slice = p_render_buffers->get_texture_slice(p_rb_scope, RB_RT_REFLECTIONS_HIT_DIST, v, 0);
		RID final_slice = (view_count > 1)
				? p_render_buffers->get_texture_slice(p_rb_scope, RB_RT_REFLECTIONS, v, 0)
				: p_render_buffers->get_texture(p_rb_scope, RB_RT_REFLECTIONS);
		RID hist_read_slice = p_render_buffers->get_texture_slice(p_rb_scope, hist_read_name, v, 0);
		RID hist_write_slice = p_render_buffers->get_texture_slice(p_rb_scope, hist_write_name, v, 0);
		RID moments_read_slice = p_render_buffers->get_texture_slice(p_rb_scope, moments_read_name, v, 0);
		RID moments_write_slice = p_render_buffers->get_texture_slice(p_rb_scope, moments_write_name, v, 0);
		RID tmp_slice = p_render_buffers->get_texture_slice(p_rb_scope, RB_RT_REFLECTIONS_TMP, v, 0);
		RID prev_guides_slice = p_render_buffers->get_texture_slice(p_rb_scope, RB_RT_REFLECTIONS_PREV_GUIDES, v, 0);

		// 1. Ray Query Reflection Trace + World-Space Hit Shading
		{
			TraceUBO ubo = {};
			MaterialStorage::store_camera(cur_inv_projs[v], ubo.inv_projection);
			MaterialStorage::store_transform(p_cam_transform, ubo.cam_transform);
			Transform3D sky_xform(p_env.sky_inv_orientation, Vector3());
			MaterialStorage::store_transform(sky_xform, ubo.sky_inv_orientation);

			ubo.ambient_color_energy[0] = p_env.ambient_color_energy.r;
			ubo.ambient_color_energy[1] = p_env.ambient_color_energy.g;
			ubo.ambient_color_energy[2] = p_env.ambient_color_energy.b;
			ubo.ambient_color_energy[3] = p_env.bg_energy_multiplier;

			ubo.reflection_color_sky_mix[0] = p_env.reflection_color.r;
			ubo.reflection_color_sky_mix[1] = p_env.reflection_color.g;
			ubo.reflection_color_sky_mix[2] = p_env.reflection_color.b;
			ubo.reflection_color_sky_mix[3] = p_env.ambient_color_sky_mix;

			ubo.sky_params[0] = p_env.radiance_border_size;
			ubo.sky_params[1] = p_env.max_roughness_lod;
			ubo.sky_params[2] = p_env.ibl_exposure_normalization;
			ubo.sky_params[3] = p_env.emissive_exposure_normalization;

			ubo.trace_size[0] = trace_size.x;
			ubo.trace_size[1] = trace_size.y;
			ubo.full_size[0] = full_size.x;
			ubo.full_size[1] = full_size.y;
			ubo.max_roughness = p_settings.max_roughness;
			ubo.max_distance = p_settings.max_distance;
			ubo.normal_bias = p_settings.normal_bias;
			ubo.frame_index = r_rt_buffers.frame_index;

			uint32_t flags = 0;
			if (p_projections[v].is_orthogonal()) {
				flags |= (1u << 0);
			}
			if (p_settings.raytraced_hit_shadows) {
				flags |= (1u << 1);
			}
			if (p_env.use_reflection_cubemap && p_env.radiance_texture.is_valid()) {
				flags |= (1u << 2);
			}
			if (p_env.use_reflection_color) {
				flags |= (1u << 3);
			}
			if (p_env.use_ambient_light) {
				flags |= (1u << 4);
			}
			if (p_env.use_ambient_cubemap && p_env.radiance_texture.is_valid()) {
				flags |= (1u << 5);
			}
			if (p_settings.half_resolution) {
				flags |= (1u << 6);
			}
			if (occluder_depth_tex.is_valid()) {
				flags |= (1u << 7);
			}
			if (p_trace_opaque_only) {
				flags |= (1u << 8);
			}
			if (ssr_tex.is_valid()) {
				flags |= (1u << 9);
				if (p_settings.resolve_ssr) {
					flags |= (1u << 10);
				}
			}
			if (p_settings.skip_denoise) {
				flags |= (1u << 11);
			}
			const bool has_sharc = p_env.use_rt_gi_sharc && p_env.sharc_keys_buffer.is_valid() && p_env.sharc_resolved_buffer.is_valid();
			if (has_sharc) {
				flags |= (1u << 12);
			}
			ubo.flags = flags;
			ubo.light_count = light_count;
			ubo.sharc_cell_size = MAX(p_env.sharc_cell_size, 0.05f);
			ubo.rt_gi_energy = MAX(p_env.rt_gi_energy, 0.0f);

			for (uint32_t i = 0; i < light_count; i++) {
				const LightDesc &l = p_lights[i];
				LightGPU &gl = ubo.lights[i];
				gl.pos_or_dir[0] = l.world_pos_or_dir.x;
				gl.pos_or_dir[1] = l.world_pos_or_dir.y;
				gl.pos_or_dir[2] = l.world_pos_or_dir.z;
				gl.pos_or_dir[3] = float(l.type);

				gl.color_range[0] = l.linear_color_energy.r;
				gl.color_range[1] = l.linear_color_energy.g;
				gl.color_range[2] = l.linear_color_energy.b;
				gl.color_range[3] = l.inv_radius;

				gl.spot_dir_cos[0] = l.world_spot_dir.x;
				gl.spot_dir_cos[1] = l.world_spot_dir.y;
				gl.spot_dir_cos[2] = l.world_spot_dir.z;
				gl.spot_dir_cos[3] = l.cos_spot_angle;

				gl.params[0] = l.attenuation;
				gl.params[1] = l.inv_spot_attenuation;
				gl.params[2] = l.casts_shadow ? 1.0f : 0.0f;
				gl.params[3] = l.shadow_opacity;
			}

			rd->buffer_update(trace_ubo, 0, sizeof(TraceUBO), &ubo);

			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, depth_tex }));
			RD::Uniform u_normal(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, normal_tex }));
			RD::Uniform u_radiance(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_mip_clamp, radiance_tex }));
			RD::Uniform u_out_refl(RD::UNIFORM_TYPE_IMAGE, 3, p_settings.skip_denoise ? final_slice : raw_slice);
			RD::Uniform u_out_dist(RD::UNIFORM_TYPE_IMAGE, 4, hit_dist_slice);
			RD::Uniform u_params(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 5, trace_ubo);
			RD::Uniform u_occ_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ nearest_clamp, occluder_depth_tex.is_valid() ? occluder_depth_tex : default_black_2d }));
			RD::Uniform u_ssr(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_clamp, ssr_tex.is_valid() ? ssr_tex : default_black_2d }));
			RD::Uniform u_sharc_keys(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, has_sharc ? p_env.sharc_keys_buffer : dummy_sharc_buffer);
			RD::Uniform u_sharc_resolved(RD::UNIFORM_TYPE_STORAGE_BUFFER, 9, has_sharc ? p_env.sharc_resolved_buffer : dummy_sharc_buffer);

			RID pass_uniform_set = uniform_set_cache->get_cache(trace_shader_rid, 1, u_depth, u_normal, u_radiance, u_out_refl, u_out_dist, u_params, u_occ_depth, u_ssr, u_sharc_keys, u_sharc_resolved);

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, trace_pipelines[trace_mode]);
			rd->compute_list_bind_uniform_set(cl, scene_uniform_set, 0);
			rd->compute_list_bind_uniform_set(cl, pass_uniform_set, 1);
			rd->compute_list_bind_uniform_set(cl, texture_uniform_set, 2);
			rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
			rd->compute_list_end();
		}

		if (p_settings.skip_denoise) {
			continue;
		}

		// 2. Reflection-Aware Temporal Accumulation (Virtual Hit Reprojection + Reinhard 5x5 Variance Clamping)
		{
			TemporalUBO tubo = {};
			MaterialStorage::store_camera(cur_inv_projs[v], tubo.inv_projection);
			MaterialStorage::store_camera(reprojections[v], tubo.reprojection);
			MaterialStorage::store_camera(prev_view_projs[v], tubo.prev_view_proj);
			MaterialStorage::store_camera(prev_inv_projs[v], tubo.prev_inv_projection);
			MaterialStorage::store_transform(p_cam_transform, tubo.cam_transform);
			tubo.trace_size[0] = trace_size.x;
			tubo.trace_size[1] = trace_size.y;
			tubo.full_size[0] = full_size.x;
			tubo.full_size[1] = full_size.y;
			tubo.history_valid = r_rt_buffers.history_valid ? 1u : 0u;
			tubo.max_history_weight = 32.0f;
			tubo.half_res = p_settings.half_resolution ? 1u : 0u;

			rd->buffer_update(temporal_ubo, 0, sizeof(TemporalUBO), &tubo);

			RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_TEMPORAL);
			RD::Uniform u_cur(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, raw_slice }));
			RD::Uniform u_dist(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, hit_dist_slice }));
			RD::Uniform u_hist(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp, hist_read_slice }));
			RD::Uniform u_prev_m(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp, moments_read_slice }));
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ nearest_clamp, depth_tex }));
			RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ nearest_clamp, normal_tex }));
			RD::Uniform u_prev_g(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ linear_clamp, prev_guides_slice }));
			RD::Uniform u_out_hist(RD::UNIFORM_TYPE_IMAGE, 7, hist_write_slice);
			RD::Uniform u_out_m(RD::UNIFORM_TYPE_IMAGE, 8, moments_write_slice);
			RD::Uniform u_out_seed(RD::UNIFORM_TYPE_IMAGE, 9, tmp_slice);
			RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 10, temporal_ubo);

			RID uset = uniform_set_cache->get_cache(shader_rid, 0, u_cur, u_dist, u_hist, u_prev_m, u_depth, u_norm, u_prev_g, u_out_hist, u_out_m, u_out_seed, u_ubo);
			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_TEMPORAL]);
			rd->compute_list_bind_uniform_set(cl, uset, 0);
			rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
			rd->compute_list_end();
		}

		// 3. Roughness-Adaptive 3-Pass Coarse-to-Fine À-Trous Filter (step 4 -> 2 -> 1)
		{
			AtrousUBO aubo = {};
			MaterialStorage::store_camera(cur_inv_projs[v], aubo.inv_projection);
			aubo.trace_size[0] = trace_size.x;
			aubo.trace_size[1] = trace_size.y;
			aubo.full_size[0] = full_size.x;
			aubo.full_size[1] = full_size.y;
			aubo.max_roughness = p_settings.max_roughness;
			aubo.flags = p_settings.half_resolution ? 2u : 0u;
			rd->buffer_update(atrous_ubo, 0, sizeof(AtrousUBO), &aubo);

			struct AtrousPassPC {
				int32_t step_size;
				float phi_color;
				uint32_t pass_flags;
				uint32_t pad0;
			};

			RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_ATROUS);
			RID atrous_out_slice = use_bilateral_upsample ? raw_slice : final_slice;
			const int32_t steps[3] = { 4, 2, 1 };
			const float phis[3] = { 5.5f, 4.0f, 3.0f };

			for (int pass = 0; pass < 3; pass++) {
				RID src_tex = (pass == 0) ? tmp_slice : ((pass == 1) ? atrous_out_slice : tmp_slice);
				RID dst_img = (pass == 0) ? atrous_out_slice : ((pass == 1) ? tmp_slice : atrous_out_slice);
				AtrousPassPC pc = { steps[pass], phis[pass], (pass == 2) ? 1u : 0u, 0u };

				RD::Uniform u_in(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, src_tex }));
				RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, depth_tex }));
				RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ nearest_clamp, normal_tex }));
				RD::Uniform u_out(RD::UNIFORM_TYPE_IMAGE, 3, dst_img);
				RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 4, atrous_ubo);

				RID uset = uniform_set_cache->get_cache(shader_rid, 0, u_in, u_depth, u_norm, u_out, u_ubo);
				RD::ComputeListID cl = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_ATROUS]);
				rd->compute_list_bind_uniform_set(cl, uset, 0);
				rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
				rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
				rd->compute_list_end();
			}
		}

		// 3.5. Depth/Normal/Roughness-Guided Bilateral Upsample (Half-Res -> Full-Res)
		// Prevents bright sky cubemap bleeding along contact seams with rough foreground objects.
		if (use_bilateral_upsample) {
			UpsampleUBO uubo = {};
			MaterialStorage::store_camera(cur_inv_projs[v], uubo.inv_projection);
			uubo.trace_size[0] = trace_size.x;
			uubo.trace_size[1] = trace_size.y;
			uubo.full_size[0] = full_size.x;
			uubo.full_size[1] = full_size.y;
			uubo.max_roughness = p_settings.max_roughness;

			rd->buffer_update(upsample_ubo, 0, sizeof(UpsampleUBO), &uubo);

			RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_UPSAMPLE);
			RD::Uniform u_in(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, raw_slice }));
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, depth_tex }));
			RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ nearest_clamp, normal_tex }));
			RD::Uniform u_out(RD::UNIFORM_TYPE_IMAGE, 3, final_slice);
			RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 4, upsample_ubo);

			RID uset = uniform_set_cache->get_cache(shader_rid, 0, u_in, u_depth, u_norm, u_out, u_ubo);
			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_UPSAMPLE]);
			rd->compute_list_bind_uniform_set(cl, uset, 0);
			rd->compute_list_dispatch_threads(cl, full_size.x, full_size.y, 1);
			rd->compute_list_end();
		}

		// 4. Store Normal/Depth Guides for Next Frame's Reprojection
		{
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
		r_rt_buffers.history_valid = true;
		r_rt_buffers.history_index ^= 1u;
	} else {
		r_rt_buffers.history_valid = false;
	}
	r_rt_buffers.frame_index++;
}
