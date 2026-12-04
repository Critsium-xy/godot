/**************************************************************************/
/*  rt_gi.cpp                                                             */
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

#include "rt_gi.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

RTGIEffect::RTGIEffect() {
	if (!HWRTScene::is_supported()) {
		return;
	}

	RD *rd = RD::get_singleton();

	{
		Vector<String> trace_modes;
		trace_modes.push_back("\n#define MODE_TRACE\n#define MODE_OCTMAP_2D\n");
		trace_modes.push_back("\n#define MODE_TRACE\n#define MODE_OCTMAP_ARRAY\n");
		trace_modes.push_back("\n#define MODE_RESTIR_TEMPORAL\n");
		trace_modes.push_back("\n#define MODE_RESTIR_SPATIAL\n");
		trace_modes.push_back("\n#define MODE_SHARC_UPDATE\n#define MODE_OCTMAP_2D\n");
		trace_modes.push_back("\n#define MODE_SHARC_UPDATE\n#define MODE_OCTMAP_ARRAY\n");
		trace_modes.push_back("\n#define MODE_SHARC_RESOLVE\n");
		String defines = "\n#define RT_GI_MAX_LIGHTS " + itos(MAX_GI_LIGHTS) + "\n";
		defines += "#define SHARC_CAPACITY " + itos(SHARC_CAPACITY) + "u\n";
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
		denoise_modes.push_back("\n#define MODE_STABILIZE\n");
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
	restir_ubo = rd->uniform_buffer_create(sizeof(ReSTIRUBO));
	temporal_ubo = rd->uniform_buffer_create(sizeof(TemporalUBO));
	guide_ubo = rd->uniform_buffer_create(sizeof(GuideUBO));
	atrous_ubo = rd->uniform_buffer_create(sizeof(AtrousUBO));
	stabilize_ubo = rd->uniform_buffer_create(sizeof(StabilizeUBO));
	resolve_ubo = rd->uniform_buffer_create(sizeof(ResolveUBO));

	sharc_dummy_buffer = rd->storage_buffer_create(16);
	if (sharc_dummy_buffer.is_valid()) {
		rd->buffer_clear(sharc_dummy_buffer, 0, 16);
	}

	initialized = trace_pipelines[TRACE_MODE_PRIMARY_2D].is_valid() &&
			trace_pipelines[TRACE_MODE_PRIMARY_ARRAY].is_valid() &&
			trace_pipelines[TRACE_MODE_RESTIR_TEMPORAL].is_valid() &&
			trace_pipelines[TRACE_MODE_RESTIR_SPATIAL].is_valid() &&
			trace_pipelines[TRACE_MODE_SHARC_UPDATE_2D].is_valid() &&
			trace_pipelines[TRACE_MODE_SHARC_UPDATE_ARRAY].is_valid() &&
			trace_pipelines[TRACE_MODE_SHARC_RESOLVE].is_valid() &&
			denoise_pipelines[DENOISE_MODE_TEMPORAL].is_valid() &&
			denoise_pipelines[DENOISE_MODE_STORE_GUIDES].is_valid() &&
			denoise_pipelines[DENOISE_MODE_ATROUS].is_valid() &&
			denoise_pipelines[DENOISE_MODE_STABILIZE].is_valid() &&
			denoise_pipelines[DENOISE_MODE_RESOLVE].is_valid() &&
			sharc_dummy_buffer.is_valid();
}

RTGIEffect::~RTGIEffect() {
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
	if (restir_ubo.is_valid()) {
		rd->free_rid(restir_ubo);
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
	if (stabilize_ubo.is_valid()) {
		rd->free_rid(stabilize_ubo);
	}
	if (resolve_ubo.is_valid()) {
		rd->free_rid(resolve_ubo);
	}

	if (sharc_dummy_buffer.is_valid()) {
		rd->free_rid(sharc_dummy_buffer);
	}
}

void RTGIEffect::_allocate_buffers(Ref<RenderSceneBuffersRD> p_render_buffers, RenderBuffers &r_rt_buffers, const Size2i &p_full_size, const Size2i &p_trace_size) {
	const uint32_t view_count = p_render_buffers->get_view_count();

	if (p_render_buffers->has_texture(RB_SCOPE_RT_GI, RB_RT_GI) &&
			(r_rt_buffers.allocated_full_size != p_full_size || r_rt_buffers.allocated_trace_size != p_trace_size || r_rt_buffers.allocated_views != view_count)) {
		p_render_buffers->clear_context(RB_SCOPE_RT_GI);
		r_rt_buffers.history_valid = false;
		r_rt_buffers.denoise_history_valid = false;
	}

	if (!p_render_buffers->has_texture(RB_SCOPE_RT_GI, RB_RT_GI)) {
		// Output texture matches Forward+ ambient_buffer binding (RGBA16F, full internal size, 2D or 2D_ARRAY).
		RD::TextureFormat tf_final;
		tf_final.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		tf_final.width = p_full_size.width;
		tf_final.height = p_full_size.height;
		tf_final.array_layers = view_count;
		tf_final.texture_type = view_count > 1 ? RD::TEXTURE_TYPE_2D_ARRAY : RD::TEXTURE_TYPE_2D;
		tf_final.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;

		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI, tf_final);

		RD::TextureFormat tf_rgba16;
		tf_rgba16.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		tf_rgba16.width = p_trace_size.width;
		tf_rgba16.height = p_trace_size.height;
		tf_rgba16.array_layers = view_count;
		tf_rgba16.texture_type = RD::TEXTURE_TYPE_2D_ARRAY;
		tf_rgba16.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;

		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_RAW_IRRAD, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_RAW_SH, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_HIST_IRRAD_A, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_HIST_IRRAD_B, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_HIST_SH_A, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_HIST_SH_B, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_STAB_IRRAD_A, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_STAB_IRRAD_B, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_STAB_SH_A, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_STAB_SH_B, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_TMP_IRRAD_A, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_TMP_IRRAD_B, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_TMP_SH_A, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_TMP_SH_B, tf_rgba16);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_PREV_GUIDES, tf_rgba16);

		RD::TextureFormat tf_moments = tf_rgba16;
		tf_moments.format = RD::DATA_FORMAT_R16G16_SFLOAT;
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_MOMENTS_A, tf_moments);
		p_render_buffers->create_texture_from_format(RB_SCOPE_RT_GI, RB_RT_GI_MOMENTS_B, tf_moments);

		r_rt_buffers.allocated_full_size = p_full_size;
		r_rt_buffers.allocated_trace_size = p_trace_size;
		r_rt_buffers.allocated_views = view_count;
		r_rt_buffers.history_valid = false;
		r_rt_buffers.denoise_history_valid = false;
	}

	const uint32_t needed_pixels = uint32_t(p_trace_size.width) * uint32_t(p_trace_size.height);
	if (r_rt_buffers.reservoir_pixel_capacity != needed_pixels || r_rt_buffers.reservoir_views != view_count) {
		r_rt_buffers.free_reservoirs();
		RD *rd = RD::get_singleton();
		const uint32_t bytes = MAX(needed_pixels, 1u) * RESERVOIR_STRIDE_BYTES;
		for (uint32_t v = 0; v < view_count; v++) {
			r_rt_buffers.reservoir_initial[v] = rd->storage_buffer_create(bytes);
			r_rt_buffers.reservoir_hist_a[v] = rd->storage_buffer_create(bytes);
			r_rt_buffers.reservoir_hist_b[v] = rd->storage_buffer_create(bytes);
			rd->buffer_clear(r_rt_buffers.reservoir_initial[v], 0, bytes);
			rd->buffer_clear(r_rt_buffers.reservoir_hist_a[v], 0, bytes);
			rd->buffer_clear(r_rt_buffers.reservoir_hist_b[v], 0, bytes);
		}
		r_rt_buffers.reservoir_pixel_capacity = needed_pixels;
		r_rt_buffers.reservoir_views = view_count;
		r_rt_buffers.history_valid = false;
		r_rt_buffers.denoise_history_valid = false;
	}
}

void RTGIEffect::render(
		Ref<RenderSceneBuffersRD> p_render_buffers,
		RenderBuffers &r_rt_buffers,
		const HWRTScene &p_hwrt_scene,
		const RID *p_normal_roughness_slices,
		const Projection *p_projections,
		const Transform3D &p_cam_transform,
		const LocalVector<RTReflectionsEffect::LightDesc> &p_lights,
		const RTReflectionsEffect::EnvironmentDesc &p_env,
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
	const Size2i sharc_grid_size(MAX(1, (full_size.x + 3) / 4), MAX(1, (full_size.y + 3) / 4));

	const uint32_t view_count = p_render_buffers->get_view_count();
	_allocate_buffers(p_render_buffers, r_rt_buffers, full_size, trace_size);

	bool use_sharc = (p_settings.multi_bounce == MULTI_BOUNCE_SHARC_WORLD_CACHE);
	if (use_sharc) {
		if (!r_rt_buffers.ensure_sharc_buffers()) {
			use_sharc = false;
		} else if (!r_rt_buffers.sharc_was_active || r_rt_buffers.sharc_dirty || Math::abs(r_rt_buffers.cached_sharc_cell_size - p_settings.sharc_cell_size) > 1e-4f) {
			r_rt_buffers.clear_sharc_cache();
			r_rt_buffers.cached_sharc_cell_size = p_settings.sharc_cell_size;
		}
	} else if (r_rt_buffers.sharc_was_active) {
		r_rt_buffers.free_sharc_buffers();
	}
	r_rt_buffers.sharc_was_active = use_sharc;

	RID sharc_keys_buf = use_sharc ? r_rt_buffers.sharc_keys_buffer : sharc_dummy_buffer;
	RID sharc_accum_buf = use_sharc ? r_rt_buffers.sharc_accum_buffer : sharc_dummy_buffer;
	RID sharc_resolved_buf = use_sharc ? r_rt_buffers.sharc_resolved_buffer : sharc_dummy_buffer;
	RID sharc_meta_buf = use_sharc ? r_rt_buffers.sharc_meta_buffer : sharc_dummy_buffer;

	RID nearest_clamp = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID linear_clamp = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID linear_mip_clamp = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR_WITH_MIPMAPS, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID default_black_2d = texture_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	const bool has_velocity_buf = p_render_buffers->has_velocity_buffer(false);

	RID radiance_tex = p_env.radiance_texture;
	if (!radiance_tex.is_valid()) {
		radiance_tex = texture_storage->texture_rd_get_default(p_env.radiance_is_array ? TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK : TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	}

	const TraceMode primary_mode = p_env.radiance_is_array ? TRACE_MODE_PRIMARY_ARRAY : TRACE_MODE_PRIMARY_2D;
	const TraceMode sharc_update_mode = p_env.radiance_is_array ? TRACE_MODE_SHARC_UPDATE_ARRAY : TRACE_MODE_SHARC_UPDATE_2D;

	RID primary_shader_rid = trace_shader.version_get_shader(trace_shader_version, primary_mode);
	RID restir_temporal_shader_rid = trace_shader.version_get_shader(trace_shader_version, TRACE_MODE_RESTIR_TEMPORAL);
	RID restir_spatial_shader_rid = trace_shader.version_get_shader(trace_shader_version, TRACE_MODE_RESTIR_SPATIAL);
	RID sharc_update_shader_rid = trace_shader.version_get_shader(trace_shader_version, sharc_update_mode);
	RID sharc_resolve_shader_rid = trace_shader.version_get_shader(trace_shader_version, TRACE_MODE_SHARC_RESOLVE);

	RID primary_scene_uset = p_hwrt_scene.get_scene_uniform_set(primary_shader_rid, 0);
	RID spatial_scene_uset = p_hwrt_scene.get_scene_uniform_set(restir_spatial_shader_rid, 0);
	RID sharc_scene_uset = p_hwrt_scene.get_scene_uniform_set(sharc_update_shader_rid, 0);
	RID bindless_tex_uset = p_hwrt_scene.get_texture_uniform_set(primary_shader_rid, 2);
	ERR_FAIL_COND(!primary_scene_uset.is_valid() || !spatial_scene_uset.is_valid() || !sharc_scene_uset.is_valid() || !bindless_tex_uset.is_valid());

	const StringName &hist_irrad_read_name = (r_rt_buffers.history_index == 0) ? RB_RT_GI_HIST_IRRAD_A : RB_RT_GI_HIST_IRRAD_B;
	const StringName &hist_irrad_write_name = (r_rt_buffers.history_index == 0) ? RB_RT_GI_HIST_IRRAD_B : RB_RT_GI_HIST_IRRAD_A;
	const StringName &hist_sh_read_name = (r_rt_buffers.history_index == 0) ? RB_RT_GI_HIST_SH_A : RB_RT_GI_HIST_SH_B;
	const StringName &hist_sh_write_name = (r_rt_buffers.history_index == 0) ? RB_RT_GI_HIST_SH_B : RB_RT_GI_HIST_SH_A;
	const StringName &stab_irrad_read_name = (r_rt_buffers.history_index == 0) ? RB_RT_GI_STAB_IRRAD_A : RB_RT_GI_STAB_IRRAD_B;
	const StringName &stab_irrad_write_name = (r_rt_buffers.history_index == 0) ? RB_RT_GI_STAB_IRRAD_B : RB_RT_GI_STAB_IRRAD_A;
	const StringName &stab_sh_read_name = (r_rt_buffers.history_index == 0) ? RB_RT_GI_STAB_SH_A : RB_RT_GI_STAB_SH_B;
	const StringName &stab_sh_write_name = (r_rt_buffers.history_index == 0) ? RB_RT_GI_STAB_SH_B : RB_RT_GI_STAB_SH_A;
	const StringName &moments_read_name = (r_rt_buffers.history_index == 0) ? RB_RT_GI_MOMENTS_A : RB_RT_GI_MOMENTS_B;
	const StringName &moments_write_name = (r_rt_buffers.history_index == 0) ? RB_RT_GI_MOMENTS_B : RB_RT_GI_MOMENTS_A;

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

	const uint32_t light_count = MIN(p_lights.size(), MAX_GI_LIGHTS);
	const uint32_t denoise_iters = MIN(p_settings.denoise_iterations, 5u);

	rd->draw_command_begin_label("Ray Traced Global Illumination");

	for (uint32_t v = 0; v < view_count; v++) {
		RID depth_tex = p_render_buffers->get_depth_texture(v);
		RID normal_tex = p_normal_roughness_slices[v];
		if (!depth_tex.is_valid() || !normal_tex.is_valid()) {
			continue;
		}
		RID velocity_tex = has_velocity_buf ? p_render_buffers->get_velocity_buffer(false, v) : RID();
		const bool view_has_velocity = velocity_tex.is_valid();
		RID velocity_bound = view_has_velocity ? velocity_tex : default_black_2d;

		RID raw_irrad_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, RB_RT_GI_RAW_IRRAD, v, 0);
		RID raw_sh_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, RB_RT_GI_RAW_SH, v, 0);
		RID final_slice = (view_count > 1)
				? p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, RB_RT_GI, v, 0)
				: p_render_buffers->get_texture(RB_SCOPE_RT_GI, RB_RT_GI);
		RID hist_irrad_read = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, hist_irrad_read_name, v, 0);
		RID hist_irrad_write = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, hist_irrad_write_name, v, 0);
		RID hist_sh_read = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, hist_sh_read_name, v, 0);
		RID hist_sh_write = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, hist_sh_write_name, v, 0);
		RID stab_irrad_read = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, stab_irrad_read_name, v, 0);
		RID stab_irrad_write = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, stab_irrad_write_name, v, 0);
		RID stab_sh_read = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, stab_sh_read_name, v, 0);
		RID stab_sh_write = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, stab_sh_write_name, v, 0);
		RID moments_read = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, moments_read_name, v, 0);
		RID moments_write = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, moments_write_name, v, 0);
		RID tmp_irrad_a = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, RB_RT_GI_TMP_IRRAD_A, v, 0);
		RID tmp_irrad_b = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, RB_RT_GI_TMP_IRRAD_B, v, 0);
		RID tmp_sh_a = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, RB_RT_GI_TMP_SH_A, v, 0);
		RID tmp_sh_b = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, RB_RT_GI_TMP_SH_B, v, 0);
		RID prev_guides_slice = p_render_buffers->get_texture_slice(RB_SCOPE_RT_GI, RB_RT_GI_PREV_GUIDES, v, 0);

		RID res_initial = r_rt_buffers.reservoir_initial[v];
		RID res_hist_read = (r_rt_buffers.history_index == 0) ? r_rt_buffers.reservoir_hist_a[v] : r_rt_buffers.reservoir_hist_b[v];
		RID res_hist_write = (r_rt_buffers.history_index == 0) ? r_rt_buffers.reservoir_hist_b[v] : r_rt_buffers.reservoir_hist_a[v];

		// Populate shared TraceUBO for both SHaRC Update and Primary Trace.
		{
			TraceUBO ubo = {};
			MaterialStorage::store_camera(cur_inv_projs[v], ubo.inv_projection);
			MaterialStorage::store_transform(p_cam_transform, ubo.cam_transform);
			MaterialStorage::store_camera(prev_view_projs[v], ubo.prev_view_proj);
			MaterialStorage::store_camera(prev_inv_projs[v], ubo.prev_inv_projection);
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
			ubo.sharc_grid_size[0] = sharc_grid_size.x;
			ubo.sharc_grid_size[1] = sharc_grid_size.y;
			ubo.max_distance = CLAMP(p_settings.max_distance, 5.0f, 200.0f);
			ubo.normal_bias = CLAMP(p_settings.normal_bias, 0.001f, 0.05f);
			ubo.bounce_energy = CLAMP(p_settings.bounce_energy, 0.0f, 1.5f);
			ubo.sharc_cell_size = CLAMP(p_settings.sharc_cell_size, 0.1f, 2.0f);
			ubo.firefly_clamp = CLAMP(p_settings.firefly_clamp, 1.0f, 50.0f);
			ubo.sample_count = CLAMP(p_settings.samples_per_pixel, 1u, 4u);
			ubo.frame_index = r_rt_buffers.frame_index;

			uint32_t flags = 0;
			if (p_settings.raytraced_hit_shadows) {
				flags |= (1u << 0);
			}
			if (p_env.use_ambient_light) {
				flags |= (1u << 1);
			}
			if (p_env.use_ambient_cubemap && p_env.radiance_texture.is_valid()) {
				flags |= (1u << 2);
			}
			if (p_settings.half_resolution) {
				flags |= (1u << 3);
			}
			if (p_settings.multi_bounce == MULTI_BOUNCE_SCREEN_FEEDBACK) {
				flags |= (1u << 4);
			} else if (use_sharc) {
				flags |= (1u << 5);
			}
			if (r_rt_buffers.history_valid && r_rt_buffers.denoise_history_valid) {
				flags |= (1u << 6);
			}
			ubo.flags = flags;
			ubo.light_count = light_count;

			for (uint32_t i = 0; i < light_count; i++) {
				const RTReflectionsEffect::LightDesc &l = p_lights[i];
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
		}

		// 1. SHaRC World-Space Multi-Bounce Cache Update (Quarter-Res 2-Bounce Path) + Resolve (once for view 0)
		if (use_sharc && v == 0) {
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, depth_tex }));
			RD::Uniform u_normal(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, normal_tex }));
			RD::Uniform u_radiance(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_mip_clamp, radiance_tex }));
			RD::Uniform u_prev_gi(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp, stab_irrad_read }));
			RD::Uniform u_prev_g(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp, prev_guides_slice }));
			RD::Uniform u_keys(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, sharc_keys_buf);
			RD::Uniform u_accum(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, sharc_accum_buf);
			RD::Uniform u_resolved(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, sharc_resolved_buf);
			RD::Uniform u_params(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 10, trace_ubo);

			RID update_uset = uniform_set_cache->get_cache(sharc_update_shader_rid, 1, u_depth, u_normal, u_radiance, u_prev_gi, u_prev_g, u_keys, u_accum, u_resolved, u_params);

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, trace_pipelines[sharc_update_mode]);
			rd->compute_list_bind_uniform_set(cl, sharc_scene_uset, 0);
			rd->compute_list_bind_uniform_set(cl, update_uset, 1);
			rd->compute_list_bind_uniform_set(cl, bindless_tex_uset, 2);
			rd->compute_list_dispatch_threads(cl, sharc_grid_size.x, sharc_grid_size.y, 1);
			rd->compute_list_end();

			// Resolve accumulated fixed-point samples into persistent EMA cache & evict stale cells.
			RD::Uniform ur_keys(RD::UNIFORM_TYPE_STORAGE_BUFFER, 0, sharc_keys_buf);
			RD::Uniform ur_accum(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, sharc_accum_buf);
			RD::Uniform ur_resolved(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, sharc_resolved_buf);
			RD::Uniform ur_meta(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, sharc_meta_buf);

			RID resolve_uset = uniform_set_cache->get_cache(sharc_resolve_shader_rid, 0, ur_keys, ur_accum, ur_resolved, ur_meta);

			RD::ComputeListID cl_res = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl_res, trace_pipelines[TRACE_MODE_SHARC_RESOLVE]);
			rd->compute_list_bind_uniform_set(cl_res, resolve_uset, 0);
			rd->compute_list_dispatch_threads(cl_res, SHARC_CAPACITY, 1, 1);
			rd->compute_list_end();
		}

		// 2. Primary Cosine-Weighted GI Candidate Trace (Burley Owen-Scrambled 2D Sobol -> Initial ReSTIR Reservoir)
		{
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, depth_tex }));
			RD::Uniform u_normal(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, normal_tex }));
			RD::Uniform u_radiance(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_mip_clamp, radiance_tex }));
			RD::Uniform u_prev_gi(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp, stab_irrad_read }));
			RD::Uniform u_prev_g(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp, prev_guides_slice }));
			RD::Uniform u_keys(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, sharc_keys_buf);
			RD::Uniform u_resolved(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, sharc_resolved_buf);
			RD::Uniform u_out_res(RD::UNIFORM_TYPE_STORAGE_BUFFER, 8, res_initial);
			RD::Uniform u_params(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 10, trace_ubo);

			RID pass_uset = uniform_set_cache->get_cache(primary_shader_rid, 1, u_depth, u_normal, u_radiance, u_prev_gi, u_prev_g, u_keys, u_resolved, u_out_res, u_params);

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, trace_pipelines[primary_mode]);
			rd->compute_list_bind_uniform_set(cl, primary_scene_uset, 0);
			rd->compute_list_bind_uniform_set(cl, pass_uset, 1);
			rd->compute_list_bind_uniform_set(cl, bindless_tex_uset, 2);
			rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
			rd->compute_list_end();
		}

		// Populate shared ReSTIRUBO for ReSTIR Temporal + Spatial Resampling.
		{
			ReSTIRUBO rubo = {};
			MaterialStorage::store_camera(cur_inv_projs[v], rubo.inv_projection);
			MaterialStorage::store_transform(p_cam_transform, rubo.cam_transform);
			MaterialStorage::store_camera(reprojections[v], rubo.reprojection);
			MaterialStorage::store_camera(prev_inv_projs[v], rubo.prev_inv_projection);
			rubo.trace_size[0] = trace_size.x;
			rubo.trace_size[1] = trace_size.y;
			rubo.full_size[0] = full_size.x;
			rubo.full_size[1] = full_size.y;
			rubo.max_distance = CLAMP(p_settings.max_distance, 5.0f, 200.0f);
			rubo.normal_bias = CLAMP(p_settings.normal_bias, 0.001f, 0.05f);
			rubo.firefly_clamp = CLAMP(p_settings.firefly_clamp, 1.0f, 50.0f);
			rubo.frame_index = r_rt_buffers.frame_index;
			rubo.history_valid = r_rt_buffers.history_valid ? 1u : 0u;
			rubo.half_res = p_settings.half_resolution ? 1u : 0u;
			rubo.has_velocity = view_has_velocity ? 1u : 0u;
			rd->buffer_update(restir_ubo, 0, sizeof(ReSTIRUBO), &rubo);
		}

		// 3. ReSTIR GI Temporal Resampling (Reservoir History Reuse -> res_hist_write)
		{
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, depth_tex }));
			RD::Uniform u_normal(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, normal_tex }));
			RD::Uniform u_prev_g(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ nearest_clamp, prev_guides_slice }));
			RD::Uniform u_res_in(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, res_initial);
			RD::Uniform u_res_prev(RD::UNIFORM_TYPE_STORAGE_BUFFER, 4, res_hist_read);
			RD::Uniform u_res_out(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, res_hist_write);
			RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 6, restir_ubo);
			RD::Uniform u_vel(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ nearest_clamp, velocity_bound }));

			RID uset = uniform_set_cache->get_cache(restir_temporal_shader_rid, 0, u_depth, u_normal, u_prev_g, u_res_in, u_res_prev, u_res_out, u_ubo, u_vel);

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, trace_pipelines[TRACE_MODE_RESTIR_TEMPORAL]);
			rd->compute_list_bind_uniform_set(cl, uset, 0);
			rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
			rd->compute_list_end();
		}

		// 4. ReSTIR GI Spatial Resampling + Visibility Validation -> Clean SH L0 + L1 + HitDistance
		{
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, depth_tex }));
			RD::Uniform u_normal(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, normal_tex }));
			RD::Uniform u_res_in(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, res_hist_write);
			RD::Uniform u_out_irrad(RD::UNIFORM_TYPE_IMAGE, 3, raw_irrad_slice);
			RD::Uniform u_out_sh(RD::UNIFORM_TYPE_IMAGE, 4, raw_sh_slice);
			RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 5, restir_ubo);

			RID uset = uniform_set_cache->get_cache(restir_spatial_shader_rid, 1, u_depth, u_normal, u_res_in, u_out_irrad, u_out_sh, u_ubo);

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, trace_pipelines[TRACE_MODE_RESTIR_SPATIAL]);
			rd->compute_list_bind_uniform_set(cl, spatial_scene_uset, 0);
			rd->compute_list_bind_uniform_set(cl, uset, 1);
			rd->compute_list_bind_uniform_set(cl, bindless_tex_uset, 2);
			rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
			rd->compute_list_end();
		}

		RID resolve_irrad_src = raw_irrad_slice;
		RID resolve_sh_src = raw_sh_slice;

		if (!p_settings.skip_denoise) {
			// 5. Pre-À-Trous SVGF Temporal Accumulation (L0 RGB + L1 Direction + Moments)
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
				tubo.history_valid = (r_rt_buffers.history_valid && r_rt_buffers.denoise_history_valid) ? 1u : 0u;
				tubo.max_history_weight = 24.0f;
				tubo.half_res = p_settings.half_resolution ? 1u : 0u;
				tubo.flags = (view_has_velocity ? 1u : 0u) | (use_sharc ? 2u : 0u);
				tubo.sharc_cell_size = CLAMP(p_settings.sharc_cell_size, 0.1f, 2.0f);

				rd->buffer_update(temporal_ubo, 0, sizeof(TemporalUBO), &tubo);

				RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_TEMPORAL);
				LocalVector<RD::Uniform> t_uniforms;
				t_uniforms.reserve(17);
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, raw_irrad_slice })));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, raw_sh_slice })));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp, hist_irrad_read })));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp, hist_sh_read })));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp, moments_read })));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ nearest_clamp, depth_tex })));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ nearest_clamp, normal_tex })));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_clamp, prev_guides_slice })));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 8, hist_irrad_write));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 9, hist_sh_write));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 10, moments_write));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 11, tmp_irrad_a));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 12, tmp_sh_a));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 13, temporal_ubo));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 14, Vector<RID>({ nearest_clamp, velocity_bound })));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 15, sharc_keys_buf));
				t_uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 16, sharc_resolved_buf));

				RID uset = uniform_set_cache->get_cache_vec(shader_rid, 0, t_uniforms);
				RD::ComputeListID cl = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_TEMPORAL]);
				rd->compute_list_bind_uniform_set(cl, uset, 0);
				rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
				rd->compute_list_end();
			}

			// 6. Hit-Distance-Aware Variance-Guided À-Trous Edge-Preserving Filter (Coarse-to-Fine, ending at step=1 polish)
			RID filtered_irrad = tmp_irrad_a;
			RID filtered_sh = tmp_sh_a;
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
					float phi_color;
					uint32_t pass_flags;
					uint32_t pad0;
				};

				RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_ATROUS);
				for (uint32_t pass = 0; pass < denoise_iters; pass++) {
					RID src_i = (pass % 2 == 0) ? tmp_irrad_a : tmp_irrad_b;
					RID dst_i = (pass % 2 == 0) ? tmp_irrad_b : tmp_irrad_a;
					RID src_s = (pass % 2 == 0) ? tmp_sh_a : tmp_sh_b;
					RID dst_s = (pass % 2 == 0) ? tmp_sh_b : tmp_sh_a;
					AtrousPassPC pc = {
						1 << (denoise_iters - 1u - pass),
						Math::lerp(7.5f, 3.5f, float(pass) / float(MAX(1u, denoise_iters - 1u))),
						0u,
						0u,
					};

					RD::Uniform u_in_i(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, src_i }));
					RD::Uniform u_in_s(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, src_s }));
					RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ nearest_clamp, depth_tex }));
					RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ nearest_clamp, normal_tex }));
					RD::Uniform u_raw_h(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ nearest_clamp, raw_irrad_slice }));
					RD::Uniform u_out_i(RD::UNIFORM_TYPE_IMAGE, 5, dst_i);
					RD::Uniform u_out_s(RD::UNIFORM_TYPE_IMAGE, 6, dst_s);
					RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 7, atrous_ubo);

					RID uset = uniform_set_cache->get_cache(shader_rid, 0, u_in_i, u_in_s, u_depth, u_norm, u_raw_h, u_out_i, u_out_s, u_ubo);
					RD::ComputeListID cl = rd->compute_list_begin();
					rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_ATROUS]);
					rd->compute_list_bind_uniform_set(cl, uset, 0);
					rd->compute_list_set_push_constant(cl, &pc, sizeof(pc));
					rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
					rd->compute_list_end();

					filtered_irrad = dst_i;
					filtered_sh = dst_s;
				}
			}

			// 7. ReBLUR-Style Post-À-Trous Temporal Stabilization (eliminates any residual low-frequency shimmer)
			{
				StabilizeUBO subo = {};
				MaterialStorage::store_camera(cur_inv_projs[v], subo.inv_projection);
				MaterialStorage::store_camera(reprojections[v], subo.reprojection);
				MaterialStorage::store_camera(prev_inv_projs[v], subo.prev_inv_projection);
				MaterialStorage::store_transform(p_cam_transform, subo.cam_transform);
				subo.trace_size[0] = trace_size.x;
				subo.trace_size[1] = trace_size.y;
				subo.full_size[0] = full_size.x;
				subo.full_size[1] = full_size.y;
				subo.history_valid = (r_rt_buffers.history_valid && r_rt_buffers.denoise_history_valid) ? 1u : 0u;
				subo.half_res = p_settings.half_resolution ? 1u : 0u;
				subo.blend_factor = 0.14f;
				subo.has_velocity = view_has_velocity ? 1u : 0u;

				rd->buffer_update(stabilize_ubo, 0, sizeof(StabilizeUBO), &subo);

				RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_STABILIZE);
				RD::Uniform u_cur_i(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, filtered_irrad }));
				RD::Uniform u_cur_s(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, filtered_sh }));
				RD::Uniform u_prev_i(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp, stab_irrad_read }));
				RD::Uniform u_prev_s(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp, stab_sh_read }));
				RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ nearest_clamp, depth_tex }));
				RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ nearest_clamp, normal_tex }));
				RD::Uniform u_prev_g(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ linear_clamp, prev_guides_slice }));
				RD::Uniform u_out_i(RD::UNIFORM_TYPE_IMAGE, 7, stab_irrad_write);
				RD::Uniform u_out_s(RD::UNIFORM_TYPE_IMAGE, 8, stab_sh_write);
				RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 9, stabilize_ubo);
				RD::Uniform u_vel(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 10, Vector<RID>({ nearest_clamp, velocity_bound }));

				RID uset = uniform_set_cache->get_cache(shader_rid, 0, u_cur_i, u_cur_s, u_prev_i, u_prev_s, u_depth, u_norm, u_prev_g, u_out_i, u_out_s, u_ubo, u_vel);
				RD::ComputeListID cl = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_STABILIZE]);
				rd->compute_list_bind_uniform_set(cl, uset, 0);
				rd->compute_list_dispatch_threads(cl, trace_size.x, trace_size.y, 1);
				rd->compute_list_end();
			}

			resolve_irrad_src = stab_irrad_write;
			resolve_sh_src = stab_sh_write;
		}

		// 8. Full-Resolution Bilateral Upsample + SH L1 Directional Evaluation -> RGBA16F ambient_buffer
		{
			ResolveUBO rubo = {};
			MaterialStorage::store_camera(cur_inv_projs[v], rubo.inv_projection);
			MaterialStorage::store_transform(p_cam_transform, rubo.cam_transform);
			rubo.trace_size[0] = trace_size.x;
			rubo.trace_size[1] = trace_size.y;
			rubo.full_size[0] = full_size.x;
			rubo.full_size[1] = full_size.y;
			rubo.energy = MAX(p_settings.energy, 0.0f);
			rubo.half_res = p_settings.half_resolution ? 1u : 0u;

			rd->buffer_update(resolve_ubo, 0, sizeof(ResolveUBO), &rubo);

			RID shader_rid = denoise_shader.version_get_shader(denoise_shader_version, DENOISE_MODE_RESOLVE);
			RD::Uniform u_in_i(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, resolve_irrad_src }));
			RD::Uniform u_in_s(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, resolve_sh_src }));
			RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ nearest_clamp, depth_tex }));
			RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ nearest_clamp, normal_tex }));
			RD::Uniform u_out(RD::UNIFORM_TYPE_IMAGE, 4, final_slice);
			RD::Uniform u_ubo(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 5, resolve_ubo);

			RID uset = uniform_set_cache->get_cache(shader_rid, 0, u_in_i, u_in_s, u_depth, u_norm, u_out, u_ubo);
			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, denoise_pipelines[DENOISE_MODE_RESOLVE]);
			rd->compute_list_bind_uniform_set(cl, uset, 0);
			rd->compute_list_dispatch_threads(cl, full_size.x, full_size.y, 1);
			rd->compute_list_end();
		}

		// 9. Store Normal/Depth Guides for Next Frame's Reprojection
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

	for (uint32_t v = 0; v < view_count; v++) {
		r_rt_buffers.prev_projections[v] = cur_corrected_projs[v];
	}
	r_rt_buffers.prev_cam_transform = p_cam_transform;
	r_rt_buffers.history_index = 1u - r_rt_buffers.history_index;
	r_rt_buffers.frame_index++;
	r_rt_buffers.history_valid = true;
	r_rt_buffers.denoise_history_valid = !p_settings.skip_denoise;
}
