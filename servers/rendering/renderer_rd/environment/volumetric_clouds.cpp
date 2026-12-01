/**************************************************************************/
/*  volumetric_clouds.cpp                                                 */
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

#include "volumetric_clouds.h"

#include "core/config/project_settings.h"
#ifdef RAYTRACING_ENABLED
#include "servers/rendering/renderer_rd/effects/hwrt_scene.h"
#endif
#include "servers/rendering/renderer_rd/environment/atmosphere.h"
#include "servers/rendering/renderer_rd/environment/fog.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

VolumetricCloudsRD *VolumetricCloudsRD::singleton = nullptr;

// --- Per-viewport buffer management ---

void VolumetricCloudsRD::VolumetricCloudBuffers::ensure_volumetric_buffers(const Size2i &p_size) {
	if (render_size == p_size && raw_color.is_valid()) {
		return;
	}
	RD *rd = RD::get_singleton();
	auto free_tex = [&](RID &r) {
		if (r.is_valid()) {
			rd->free_rid(r);
			r = RID();
		}
	};
	free_tex(raw_color);
	free_tex(raw_depth);
	for (int i = 0; i < 2; i++) {
		free_tex(history_color[i]);
		free_tex(history_depth[i]);
	}

	render_size = p_size;
	history_valid = false;
	history_index = 0;

	RD::TextureFormat tf_col;
	tf_col.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	tf_col.texture_type = RD::TEXTURE_TYPE_2D;
	tf_col.width = p_size.x;
	tf_col.height = p_size.y;
	tf_col.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;

	RD::TextureFormat tf_depth;
	tf_depth.format = RD::DATA_FORMAT_R32G32_SFLOAT;
	tf_depth.texture_type = RD::TEXTURE_TYPE_2D;
	tf_depth.width = p_size.x;
	tf_depth.height = p_size.y;
	tf_depth.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;

	raw_color = rd->texture_create(tf_col, RD::TextureView());
	raw_depth = rd->texture_create(tf_depth, RD::TextureView());
	for (int i = 0; i < 2; i++) {
		history_color[i] = rd->texture_create(tf_col, RD::TextureView());
		history_depth[i] = rd->texture_create(tf_depth, RD::TextureView());
	}
}

void VolumetricCloudsRD::VolumetricCloudBuffers::ensure_sky_baked_buffers(int p_size) {
	if (sky_baked_size == p_size && sky_baked_tex[0].is_valid()) {
		return;
	}
	RD *rd = RD::get_singleton();
	for (int i = 0; i < 3; i++) {
		if (sky_baked_tex[i].is_valid()) {
			rd->free_rid(sky_baked_tex[i]);
			sky_baked_tex[i] = RID();
		}
	}

	sky_baked_size = p_size;
	sky_baked_write_slot = 0;
	sky_baked_from_slot = 1;
	sky_baked_to_slot = 2;
	sky_baked_tile_idx = 0;
	sky_baked_needs_full_init = true;

	RD::TextureFormat tf;
	tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	tf.texture_type = RD::TEXTURE_TYPE_2D;
	tf.width = p_size;
	tf.height = p_size;
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;

	for (int i = 0; i < 3; i++) {
		sky_baked_tex[i] = rd->texture_create(tf, RD::TextureView());
	}
}

void VolumetricCloudsRD::VolumetricCloudBuffers::ensure_shadow_map(int p_size) {
	if (shadow_map_size == p_size && shadow_map.is_valid()) {
		return;
	}
	RD *rd = RD::get_singleton();
	if (shadow_map.is_valid()) {
		rd->free_rid(shadow_map);
		shadow_map = RID();
	}

	shadow_map_size = p_size;
	RD::TextureFormat tf;
	tf.format = RD::DATA_FORMAT_R16_SFLOAT;
	tf.texture_type = RD::TEXTURE_TYPE_2D;
	tf.width = p_size;
	tf.height = p_size;
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	shadow_map = rd->texture_create(tf, RD::TextureView());
}

void VolumetricCloudsRD::VolumetricCloudBuffers::ensure_vol_shadow_map(int p_size, int p_slices) {
	if (vol_shadow_size == p_size && vol_shadow_slices == p_slices && vol_shadow_map.is_valid()) {
		return;
	}
	RD *rd = RD::get_singleton();
	if (vol_shadow_map.is_valid()) {
		rd->free_rid(vol_shadow_map);
		vol_shadow_map = RID();
	}
	vol_shadow_size = p_size;
	vol_shadow_slices = p_slices;
	RD::TextureFormat tf;
	tf.format = RD::DATA_FORMAT_R16_SFLOAT;
	tf.texture_type = RD::TEXTURE_TYPE_3D;
	tf.width = p_size;
	tf.height = p_size;
	tf.depth = p_slices;
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	vol_shadow_map = rd->texture_create(tf, RD::TextureView());
}

void VolumetricCloudsRD::VolumetricCloudBuffers::free_buffers() {
	RD *rd = RD::get_singleton();
	if (!rd) {
		return;
	}
	auto free_tex = [&](RID &r) {
		if (r.is_valid()) {
			rd->free_rid(r);
			r = RID();
		}
	};
	free_tex(raw_color);
	free_tex(raw_depth);
	for (int i = 0; i < 2; i++) {
		free_tex(history_color[i]);
		free_tex(history_depth[i]);
	}
	for (int i = 0; i < 3; i++) {
		free_tex(sky_baked_tex[i]);
	}
	free_tex(shadow_map);
	free_tex(vol_shadow_map);
	render_size = Size2i();
	sky_baked_size = 0;
	shadow_map_size = 0;
	vol_shadow_size = 0;
	vol_shadow_slices = 0;
	shadow_params = CloudShadowParams();
	history_valid = false;
	sky_baked_needs_full_init = true;
}

// --- VolumetricCloudsRD lifecycle ---

VolumetricCloudsRD::VolumetricCloudsRD() {
	singleton = this;
}

VolumetricCloudsRD::~VolumetricCloudsRD() {
	cleanup();
	if (singleton == this) {
		singleton = nullptr;
	}
}

void VolumetricCloudsRD::init() {
	if (initialized) {
		return;
	}

	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	{
		Vector<String> noise_modes;
		noise_modes.push_back("\n#define MODE_SHAPE_3D\n");
		noise_modes.push_back("\n#define MODE_DETAIL_3D\n");
		noise_modes.push_back("\n#define MODE_WEATHER_2D\n");
		noise_shader.initialize(noise_modes);
		noise_shader_version = noise_shader.version_create();
		for (int i = 0; i < 3; i++) {
			noise_pipelines[i] = rd->compute_pipeline_create(noise_shader.version_get_shader(noise_shader_version, i));
		}
	}

	{
		Vector<String> modes;
		modes.push_back("");

		sky_baked_shader.initialize(modes);
		sky_baked_shader_version = sky_baked_shader.version_create();
		sky_baked_pipeline = rd->compute_pipeline_create(sky_baked_shader.version_get_shader(sky_baked_shader_version, 0));

		Vector<ShaderRD::VariantDefine> rm_modes;
		rm_modes.push_back(ShaderRD::VariantDefine(0, "", true));
		rm_modes.push_back(ShaderRD::VariantDefine(1, "\n#define ENABLE_RT_SHADOWS\n", false));
		LightStorage *ls = LightStorage::get_singleton();
		uint32_t max_dir_lights = (ls != nullptr && ls->get_max_directional_lights() > 0) ? ls->get_max_directional_lights() : 8;
		String rm_defines = "\n#define MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS " + itos(max_dir_lights) + "\n";
		raymarch_shader.initialize(rm_modes, rm_defines);
		raymarch_shader_version = raymarch_shader.version_create();
		raymarch_pipelines[0] = rd->compute_pipeline_create(raymarch_shader.version_get_shader(raymarch_shader_version, 0));
#ifdef RAYTRACING_ENABLED
		rt_shadows_supported = HWRTScene::is_supported();
		if (rt_shadows_supported) {
			raymarch_shader.enable_group(1);
			RID rt_sh = raymarch_shader.version_get_shader(raymarch_shader_version, 1);
			if (rt_sh.is_valid()) {
				raymarch_pipelines[1] = rd->compute_pipeline_create(rt_sh);
			}
		}
#endif

		temporal_shader.initialize(modes);
		temporal_shader_version = temporal_shader.version_create();
		temporal_pipeline = rd->compute_pipeline_create(temporal_shader.version_get_shader(temporal_shader_version, 0));

		sky_octmap_shader.initialize(modes);
		sky_octmap_shader_version = sky_octmap_shader.version_create();
		sky_octmap_pipeline = rd->compute_pipeline_create(sky_octmap_shader.version_get_shader(sky_octmap_shader_version, 0));
	}

	{
		Vector<String> shadow_modes;
		shadow_modes.push_back("\n#define MODE_SKY_2D\n");
		shadow_modes.push_back("\n#define MODE_VOLUME_3D\n");
		shadow_shader.initialize(shadow_modes);
		shadow_shader_version = shadow_shader.version_create();
		for (int i = 0; i < 2; i++) {
			shadow_pipelines[i] = rd->compute_pipeline_create(shadow_shader.version_get_shader(shadow_shader_version, i));
		}
	}

	{
		Vector<String> comp_modes;
		comp_modes.push_back("\n#define MODE_SKY_BAKED\n");
		comp_modes.push_back("\n#define MODE_VOLUMETRIC\n");
		composite_shader.initialize(comp_modes);
		composite_shader_version = composite_shader.version_create();
		for (int i = 0; i < 2; i++) {
			composite_pipelines[i] = rd->compute_pipeline_create(composite_shader.version_get_shader(composite_shader_version, i));
		}
	}

	ubo = rd->uniform_buffer_create(sizeof(VolumetricCloudUBO));
	volume_ssbo = rd->storage_buffer_create(sizeof(CloudVolumeGPU) * MAX_CLOUD_VOLUMES);

	RD::SamplerState ss_rep;
	ss_rep.mag_filter = RD::SAMPLER_FILTER_LINEAR;
	ss_rep.min_filter = RD::SAMPLER_FILTER_LINEAR;
	ss_rep.mip_filter = RD::SAMPLER_FILTER_LINEAR;
	ss_rep.repeat_u = RD::SAMPLER_REPEAT_MODE_REPEAT;
	ss_rep.repeat_v = RD::SAMPLER_REPEAT_MODE_REPEAT;
	ss_rep.repeat_w = RD::SAMPLER_REPEAT_MODE_REPEAT;
	linear_repeat_sampler = rd->sampler_create(ss_rep);

	RD::SamplerState ss_clamp;
	ss_clamp.mag_filter = RD::SAMPLER_FILTER_LINEAR;
	ss_clamp.min_filter = RD::SAMPLER_FILTER_LINEAR;
	ss_clamp.mip_filter = RD::SAMPLER_FILTER_LINEAR;
	ss_clamp.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	ss_clamp.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	ss_clamp.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	linear_clamp_sampler = rd->sampler_create(ss_clamp);

	RD::SamplerState ss_clamp_mip = ss_clamp;
	ss_clamp_mip.max_lod = 1e20f;
	linear_clamp_mip_sampler = rd->sampler_create(ss_clamp_mip);

	initialized = true;
}

void VolumetricCloudsRD::cleanup() {
	if (!initialized) {
		return;
	}

	RD *rd = RD::get_singleton();
	if (rd) {
		auto free_if = [&](RID &r) {
			if (r.is_valid()) {
				rd->free_rid(r);
				r = RID();
			}
		};
		for (int i = 0; i < 3; i++) {
			free_if(noise_pipelines[i]);
		}
		free_if(sky_baked_pipeline);
		for (int i = 0; i < 2; i++) {
			free_if(raymarch_pipelines[i]);
		}
		free_if(temporal_pipeline);
		for (int i = 0; i < 2; i++) {
			free_if(shadow_pipelines[i]);
		}
		free_if(sky_octmap_pipeline);
		for (int i = 0; i < 2; i++) {
			free_if(composite_pipelines[i]);
		}
		free_if(ubo);
		free_if(volume_ssbo);
		free_if(linear_repeat_sampler);
		free_if(linear_clamp_sampler);
		free_if(linear_clamp_mip_sampler);
		free_if(default_shape_3d);
		free_if(default_detail_3d);
		free_if(default_weather_2d);
		for (int i = 0; i < 3; i++) {
			free_if(refl_cloud_octmap[i]);
		}
		LocalVector<RID> vol_rids = volume_owner.get_owned_list();
		for (const RID &r : vol_rids) {
			CloudVolumeData *vd = volume_owner.get_or_null(r);
			if (vd) {
				_free_volume_baked_textures(vd);
			}
		}
	}

	if (noise_shader_version.is_valid()) {
		noise_shader.version_free(noise_shader_version);
		noise_shader_version = RID();
	}
	if (sky_baked_shader_version.is_valid()) {
		sky_baked_shader.version_free(sky_baked_shader_version);
		sky_baked_shader_version = RID();
	}
	if (raymarch_shader_version.is_valid()) {
		raymarch_shader.version_free(raymarch_shader_version);
		raymarch_shader_version = RID();
	}
	if (temporal_shader_version.is_valid()) {
		temporal_shader.version_free(temporal_shader_version);
		temporal_shader_version = RID();
	}
	if (composite_shader_version.is_valid()) {
		composite_shader.version_free(composite_shader_version);
		composite_shader_version = RID();
	}
	if (shadow_shader_version.is_valid()) {
		shadow_shader.version_free(shadow_shader_version);
		shadow_shader_version = RID();
	}
	if (sky_octmap_shader_version.is_valid()) {
		sky_octmap_shader.version_free(sky_octmap_shader_version);
		sky_octmap_shader_version = RID();
	}

	noises_generated = false;
	initialized = false;
}

void VolumetricCloudsRD::_ensure_default_noises() {
	if (noises_generated) {
		return;
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();

	rd->draw_command_begin_label("VolumetricCloud: Generate Procedural Noises");

	// 1. Shape 3D (128^3 RGBA8)
	{
		constexpr int S = 128;
		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
		tf.texture_type = RD::TEXTURE_TYPE_3D;
		tf.width = S;
		tf.height = S;
		tf.depth = S;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
		default_shape_3d = rd->texture_create(tf, RD::TextureView());

		RD::Uniform u(RD::UNIFORM_TYPE_IMAGE, 0, default_shape_3d);
		RID sh = noise_shader.version_get_shader(noise_shader_version, 0);
		int32_t pc[4] = { S, 0, 0, 0 };

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, noise_pipelines[0]);
		rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u), 0);
		rd->compute_list_set_push_constant(cl, pc, sizeof(pc));
		rd->compute_list_dispatch(cl, S / 4, S / 4, S / 4);
		rd->compute_list_end();
	}

	// 2. Detail 3D (32^3 RGBA8)
	{
		constexpr int S = 32;
		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
		tf.texture_type = RD::TEXTURE_TYPE_3D;
		tf.width = S;
		tf.height = S;
		tf.depth = S;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
		default_detail_3d = rd->texture_create(tf, RD::TextureView());

		RD::Uniform u(RD::UNIFORM_TYPE_IMAGE, 0, default_detail_3d);
		RID sh = noise_shader.version_get_shader(noise_shader_version, 1);
		int32_t pc[4] = { S, 0, 0, 0 };

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, noise_pipelines[1]);
		rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u), 0);
		rd->compute_list_set_push_constant(cl, pc, sizeof(pc));
		rd->compute_list_dispatch(cl, S / 4, S / 4, S / 4);
		rd->compute_list_end();
	}

	// 3. Weather 2D (512^2 RGBA8)
	{
		constexpr int S = 512;
		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
		tf.texture_type = RD::TEXTURE_TYPE_2D;
		tf.width = S;
		tf.height = S;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
		default_weather_2d = rd->texture_create(tf, RD::TextureView());

		RD::Uniform u(RD::UNIFORM_TYPE_IMAGE, 0, default_weather_2d);
		RID sh = noise_shader.version_get_shader(noise_shader_version, 2);
		int32_t pc[4] = { S, 0, 0, 0 };

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, noise_pipelines[2]);
		rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u), 0);
		rd->compute_list_set_push_constant(cl, pc, sizeof(pc));
		rd->compute_list_dispatch(cl, S / 8, S / 8, 1);
		rd->compute_list_end();
	}

	rd->draw_command_end_label();
	noises_generated = true;
}

void VolumetricCloudsRD::_ensure_refl_octmap() {
	if (refl_cloud_octmap[0].is_valid()) {
		return;
	}
	RD *rd = RD::get_singleton();
	RD::TextureFormat tf;
	tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	tf.texture_type = RD::TEXTURE_TYPE_2D;
	tf.width = REFL_OCTMAP_SIZE;
	tf.height = REFL_OCTMAP_SIZE;
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;
	for (int i = 0; i < 3; i++) {
		refl_cloud_octmap[i] = rd->texture_create(tf, RD::TextureView());
	}
	refl_write_slot = 0;
	refl_from_slot = 1;
	refl_to_slot = 2;
	refl_needs_full_init = true;
	refl_tile_idx = 0;
	refl_blend = 1.0f;
}

RID VolumetricCloudsRD::allocate_rid() {
	return cloud_owner.allocate_rid();
}

void VolumetricCloudsRD::initialize_rid(RID p_rid) {
	cloud_owner.initialize_rid(p_rid, CloudData());
}

void VolumetricCloudsRD::free_rid(RID p_rid) {
	if (cloud_owner.owns(p_rid)) {
		cloud_owner.free(p_rid);
	}
}

void VolumetricCloudsRD::set_parameters(RID p_rid, const Dictionary &p_params) {
	CloudData *cd = cloud_owner.get_or_null(p_rid);
	ERR_FAIL_NULL(cd);

	auto rf = [&](const char *k, float &v) {
		if (p_params.has(k)) {
			v = float(p_params[k]);
		}
	};
	auto ri = [&](const char *k, int &v) {
		if (p_params.has(k)) {
			v = int(p_params[k]);
		}
	};
	auto rb = [&](const char *k, bool &v) {
		if (p_params.has(k)) {
			v = bool(p_params[k]);
		}
	};
	auto rc = [&](const char *k, Color &v) {
		if (p_params.has(k)) {
			v = Color(p_params[k]);
		}
	};
	auto rv2 = [&](const char *k, Vector2 &v) {
		if (p_params.has(k)) {
			v = Vector2(p_params[k]);
		}
	};
	auto rrid = [&](const char *k, RID &v) {
		if (p_params.has(k)) {
			v = p_params[k];
		}
	};

	rb("enabled", cd->enabled);
	ri("render_mode", cd->render_mode);
	rf("coverage", cd->coverage);
	rf("density", cd->density);
	rf("sharpness", cd->sharpness);
	rf("cloud_floor", cd->cloud_floor);
	rf("cloud_ceiling", cd->cloud_ceiling);
	rf("cloud_scale", cd->cloud_scale);
	rf("vertical_noise_detail", cd->vertical_noise_detail);

	rf("detail_erosion", cd->detail_erosion);
	rf("detail_inversion_height", cd->detail_inversion_height);
	rf("coverage_density_influence", cd->coverage_density_influence);
	rf("curl_strength", cd->curl_strength);
	rf("cloud_type_influence", cd->cloud_type_influence);
	rf("cloud_type_scale", cd->cloud_type_scale);
	rf("cloud_type_bias", cd->cloud_type_bias);
	rf("cloud_type_contrast", cd->cloud_type_contrast);

	rb("weather_map_as_mask", cd->weather_map_as_mask);
	rf("weather_map_world_size", cd->weather_map_world_size);

	rf("light_absorption", cd->light_absorption);
	rf("powder_strength", cd->powder_strength);
	rf("anisotropy", cd->anisotropy);
	rf("back_anisotropy", cd->back_anisotropy);
	ri("multi_scatter_octaves", cd->multi_scatter_octaves);
	rf("ambient_occlusion_strength", cd->ambient_occlusion_strength);
	rf("silver_lining_intensity", cd->silver_lining_intensity);
	rc("ambient_color", cd->ambient_color);
	rf("ambient_sky_affect", cd->ambient_sky_affect);
	rf("aerial_perspective_distance", cd->aerial_perspective_distance);
	rf("sky_reflection_affect", cd->sky_reflection_affect);
	rf("sky_ambient_affect", cd->sky_ambient_affect);

	rv2("wind_direction", cd->wind_direction);
	rf("wind_speed", cd->wind_speed);
	rf("detail_wind_speed", cd->detail_wind_speed);

	rb("cast_shadows", cd->cast_shadows);
	ri("shadow_map_size", cd->shadow_map_size);
	rf("shadow_coverage_radius", cd->shadow_coverage_radius);
	rf("shadow_strength", cd->shadow_strength);
	rb("shadow_pcf_filter", cd->shadow_pcf_filter);
	rf("god_rays_intensity", cd->god_rays_intensity);
	rf("god_rays_density", cd->god_rays_density);
	rf("god_rays_max_distance", cd->god_rays_max_distance);
	rf("god_rays_threshold", cd->god_rays_threshold);
	rf("god_rays_shadow_darkening", cd->god_rays_shadow_darkening);

	ri("resolution_scale", cd->resolution_scale);
	ri("max_steps", cd->max_steps);
	ri("light_steps", cd->light_steps);
	rf("temporal_blend", cd->temporal_blend);
	rf("spatial_denoise_strength", cd->spatial_denoise_strength);
	ri("sky_baked_resolution", cd->sky_baked_resolution);
	ri("sky_baked_update_frames", cd->sky_baked_update_frames);

	rrid("weather_map", cd->weather_map);
	rrid("height_profile_1", cd->height_profile_1);
	rrid("height_profile_2", cd->height_profile_2);
	rrid("shape_noise", cd->shape_noise);
	rrid("detail_noise", cd->detail_noise);

	cd->version++;
}

RID VolumetricCloudsRD::allocate_volume_rid() {
	return volume_owner.allocate_rid();
}

void VolumetricCloudsRD::initialize_volume_rid(RID p_rid) {
	volume_owner.initialize_rid(p_rid, CloudVolumeData());
}

void VolumetricCloudsRD::_free_volume_baked_textures(CloudVolumeData *p_vd) {
	if (!p_vd) {
		return;
	}
	RD *rd = RD::get_singleton();
	if (rd) {
		if (p_vd->baked_albedo_density_3d.is_valid()) {
			rd->free_rid(p_vd->baked_albedo_density_3d);
		}
		if (p_vd->baked_emission_3d.is_valid()) {
			rd->free_rid(p_vd->baked_emission_3d);
		}
	}
	p_vd->baked_albedo_density_3d = RID();
	p_vd->baked_emission_3d = RID();
	p_vd->baked_res = 0;
	p_vd->baked_material = RID();
	p_vd->baked_version = 0;
	p_vd->baked_time = -1.0;
}

void VolumetricCloudsRD::free_volume_rid(RID p_rid) {
	if (volume_owner.owns(p_rid)) {
		CloudVolumeData *vd = volume_owner.get_or_null(p_rid);
		_free_volume_baked_textures(vd);
		volume_owner.free(p_rid);
	}
}

void VolumetricCloudsRD::set_volume_transform(RID p_rid, const Transform3D &p_transform) {
	CloudVolumeData *vd = volume_owner.get_or_null(p_rid);
	if (!vd) {
		return;
	}
	vd->transform = p_transform;
}

void VolumetricCloudsRD::set_volume_visible(RID p_rid, bool p_visible) {
	CloudVolumeData *vd = volume_owner.get_or_null(p_rid);
	if (!vd) {
		return;
	}
	vd->visible = p_visible;
}

void VolumetricCloudsRD::set_volume_parameters(RID p_rid, const Dictionary &p_params) {
	CloudVolumeData *vd = volume_owner.get_or_null(p_rid);
	if (!vd) {
		return;
	}
	auto rf = [&](const char *k, float &v) {
		if (p_params.has(k)) {
			v = float(p_params[k]);
		}
	};
	auto ri = [&](const char *k, int &v) {
		if (p_params.has(k)) {
			v = int(p_params[k]);
		}
	};
	auto rb = [&](const char *k, bool &v) {
		if (p_params.has(k)) {
			v = bool(p_params[k]);
		}
	};

	ri("shape", vd->shape);
	ri("blend_mode", vd->blend_mode);
	if (p_params.has("size")) {
		vd->size = Vector3(p_params["size"]);
	}
	rf("edge_fade", vd->edge_fade);
	rf("density", vd->density);
	rf("coverage", vd->coverage);
	rf("noise_scale", vd->noise_scale);
	rf("detail_erosion", vd->detail_erosion);
	if (p_params.has("albedo_color")) {
		vd->albedo_color = Color(p_params["albedo_color"]);
	}
	rf("absorption", vd->absorption);
	rf("anisotropy", vd->anisotropy);
	if (p_params.has("emission_color")) {
		vd->emission_color = Color(p_params["emission_color"]);
	}
	rf("emission_energy", vd->emission_energy);
	rf("emission_threshold", vd->emission_threshold);
	if (p_params.has("wind_direction")) {
		vd->wind_direction = Vector2(p_params["wind_direction"]);
	}
	rf("wind_speed", vd->wind_speed);
	rb("cast_shadow", vd->cast_shadow);
	rb("receive_shadow", vd->receive_shadow);
	rf("shadow_strength", vd->shadow_strength);
	rf("shadow_softness", vd->shadow_softness);
	if (p_params.has("material")) {
		RID new_mat = p_params["material"];
		if (new_mat != vd->material) {
			vd->material = new_mat;
			if (!vd->material.is_valid()) {
				_free_volume_baked_textures(vd);
			}
		}
	}
	ri("bake_resolution", vd->bake_resolution);
	if (p_params.has("scenario")) {
		vd->scenario = p_params["scenario"];
	}
}

bool VolumetricCloudsRD::is_sky_cloud_active(RID p_cloud_rid) const {
	if (!initialized || !p_cloud_rid.is_valid()) {
		return false;
	}
	const CloudData *cd = cloud_owner.get_or_null(p_cloud_rid);
	return cd != nullptr && cd->enabled && cd->density > 0.0001f && cd->coverage > 0.0001f;
}

bool VolumetricCloudsRD::has_visible_cloud_volumes() const {
	if (!initialized || volume_owner.get_rid_count() == 0) {
		return false;
	}
	LocalVector<RID> rids = volume_owner.get_owned_list();
	for (const RID &r : rids) {
		const CloudVolumeData *vd = volume_owner.get_or_null(r);
		if (!vd || !vd->visible) {
			continue;
		}
		if (active_scenario.is_valid() && vd->scenario.is_valid() && vd->scenario != active_scenario) {
			continue;
		}
		if (vd->blend_mode == 0 && vd->density > 0.0001f && (vd->material.is_valid() || vd->coverage > 0.0001f)) {
			return true;
		}
	}
	return false;
}

bool VolumetricCloudsRD::is_cloud_active(RID p_cloud_rid) const {
	if (!initialized) {
		return false;
	}
	if (has_visible_cloud_volumes()) {
		return true;
	}
	if (!p_cloud_rid.is_valid()) {
		return false;
	}
	const CloudData *cd = cloud_owner.get_or_null(p_cloud_rid);
	return cd != nullptr && cd->enabled && cd->density > 0.0001f && cd->coverage > 0.0001f;
}

float VolumetricCloudsRD::get_sky_reflection_affect(RID p_cloud_rid) const {
	const CloudData *cd = cloud_owner.get_or_null(p_cloud_rid);
	return cd ? CLAMP(cd->sky_reflection_affect, 0.0f, 1.0f) : 0.0f;
}

float VolumetricCloudsRD::get_sky_ambient_affect(RID p_cloud_rid) const {
	const CloudData *cd = cloud_owner.get_or_null(p_cloud_rid);
	return cd ? CLAMP(cd->sky_ambient_affect, 0.0f, 1.0f) : 0.0f;
}

int VolumetricCloudsRD::_gather_cloud_volumes(const RenderDataRD *p_render_data, double p_time, bool p_for_shadow, bool &r_has_shadow_volumes, LocalVector<AABB> *r_out_aabbs, float p_max_shadow_distance, RID *r_custom_ad, RID *r_custom_em) {
	r_has_shadow_volumes = false;
	if (r_out_aabbs) {
		r_out_aabbs->clear();
	}
	TextureStorage *tex_storage = TextureStorage::get_singleton();
	RID default_3d_white = tex_storage ? tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE) : RID();
	RID default_3d_black = tex_storage ? tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_3D_BLACK) : RID();
	if (r_custom_ad) {
		for (int s = 0; s < MAX_CUSTOM_MATERIAL_SLOTS; s++) {
			r_custom_ad[s] = default_3d_white;
		}
	}
	if (r_custom_em) {
		for (int s = 0; s < MAX_CUSTOM_MATERIAL_SLOTS; s++) {
			r_custom_em[s] = default_3d_black;
		}
	}
	if (!initialized || volume_owner.get_rid_count() == 0 || !volume_ssbo.is_valid()) {
		return 0;
	}

	Vector<Plane> frustum_planes;
	bool use_shadow_dist_cull = p_for_shadow && p_max_shadow_distance > 0.0f && p_render_data && p_render_data->scene_data;
	AABB shadow_dist_aabb;
	if (use_shadow_dist_cull) {
		Vector3 cam_pos = p_render_data->scene_data->cam_transform.origin;
		Vector3 ext(p_max_shadow_distance, p_max_shadow_distance, p_max_shadow_distance);
		shadow_dist_aabb = AABB(cam_pos - ext, ext * 2.0f);
	}
	if (!p_for_shadow && p_render_data && p_render_data->scene_data) {
		frustum_planes = p_render_data->scene_data->view_projection[0].get_projection_planes(p_render_data->scene_data->cam_transform);
	}

	LocalVector<RID> rids = volume_owner.get_owned_list();

	CloudVolumeGPU gpu_vols[MAX_CLOUD_VOLUMES];
	int count = 0;
	int add_count = 0;
	int custom_slot_count = 0;
	float t_sec = float(p_time);
	Fog *fog_singleton = Fog::get_singleton();

	for (const RID &r : rids) {
		if (count >= MAX_CLOUD_VOLUMES) {
			break;
		}
		CloudVolumeData *vd = volume_owner.get_or_null(r);
		if (!vd || !vd->visible) {
			continue;
		}
		if (active_scenario.is_valid() && vd->scenario.is_valid() && vd->scenario != active_scenario) {
			continue;
		}
		if (vd->blend_mode == 0 && (vd->density <= 0.0001f || (!vd->material.is_valid() && vd->coverage <= 0.0001f))) {
			continue;
		}
		if (p_for_shadow && (!vd->cast_shadow || (vd->blend_mode == 0 && vd->shadow_strength <= 0.001f))) {
			continue;
		}
		if (Math::is_zero_approx(vd->transform.basis.determinant())) {
			continue;
		}

		Vector3 half_size = Vector3(MAX(vd->size.x, 0.1f), MAX(vd->size.y, 0.1f), MAX(vd->size.z, 0.1f)) * 0.5f;
		AABB world_aabb;
		if ((!p_for_shadow && frustum_planes.size() == 6) || use_shadow_dist_cull || (r_out_aabbs != nullptr && vd->blend_mode == 0)) {
			AABB local_aabb(-half_size, half_size * 2.0f);
			world_aabb = vd->transform.xform(local_aabb);
		}
		if (use_shadow_dist_cull && !world_aabb.intersects(shadow_dist_aabb)) {
			continue;
		}
		if (!p_for_shadow && frustum_planes.size() == 6) {
			bool culled = false;
			for (int p = 0; p < 6; p++) {
				if (frustum_planes[p].distance_to(world_aabb.get_support(-frustum_planes[p].normal)) > 0.0f) {
					culled = true;
					break;
				}
			}
			if (culled) {
				continue;
			}
		}

		// Optional local object-space 3D baking for custom FogMaterial / shader_type fog.
		int mat_slot = -1;
		if (vd->material.is_valid() && fog_singleton && custom_slot_count < MAX_CUSTOM_MATERIAL_SLOTS) {
			uint64_t mat_ver = 0;
			bool mat_uses_time = false;
			if (fog_singleton->get_fog_material_bake_info(vd->material, mat_ver, mat_uses_time)) {
				int res = CLAMP(vd->bake_resolution, 16, 128);
				if (vd->baked_res != res || !vd->baked_albedo_density_3d.is_valid() || !vd->baked_emission_3d.is_valid()) {
					_free_volume_baked_textures(vd);
					RD::TextureFormat tf;
					tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
					tf.texture_type = RD::TEXTURE_TYPE_3D;
					tf.width = res;
					tf.height = res;
					tf.depth = res;
					tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
					vd->baked_albedo_density_3d = RD::get_singleton()->texture_create(tf, RD::TextureView());
					vd->baked_emission_3d = RD::get_singleton()->texture_create(tf, RD::TextureView());
					vd->baked_res = res;
				}
				bool needs_bake = (vd->baked_material != vd->material) ||
						(vd->baked_version != mat_ver) ||
						(vd->baked_transform != vd->transform) ||
						(vd->baked_size != vd->size) ||
						(vd->baked_shape != vd->shape) ||
						(mat_uses_time && vd->baked_time != p_time);
				if (needs_bake) {
					if (fog_singleton->bake_fog_material_to_local_3d(vd->material, vd->transform, vd->size, vd->shape, vd->baked_albedo_density_3d, vd->baked_emission_3d, res, p_time)) {
						vd->baked_material = vd->material;
						vd->baked_version = mat_ver;
						vd->baked_transform = vd->transform;
						vd->baked_size = vd->size;
						vd->baked_shape = vd->shape;
						vd->baked_time = p_time;
					}
				}
				if (vd->baked_albedo_density_3d.is_valid() && vd->baked_emission_3d.is_valid()) {
					mat_slot = custom_slot_count++;
					if (r_custom_ad) {
						r_custom_ad[mat_slot] = vd->baked_albedo_density_3d;
					}
					if (r_custom_em) {
						r_custom_em[mat_slot] = vd->baked_emission_3d;
					}
				}
			}
		}

		Transform3D inv_xform = vd->transform.affine_inverse();
		CloudVolumeGPU &gv = gpu_vols[count];
		gv.inv_xform_row0[0] = inv_xform.basis.rows[0][0];
		gv.inv_xform_row0[1] = inv_xform.basis.rows[0][1];
		gv.inv_xform_row0[2] = inv_xform.basis.rows[0][2];
		gv.inv_xform_row0[3] = inv_xform.origin.x;

		gv.inv_xform_row1[0] = inv_xform.basis.rows[1][0];
		gv.inv_xform_row1[1] = inv_xform.basis.rows[1][1];
		gv.inv_xform_row1[2] = inv_xform.basis.rows[1][2];
		gv.inv_xform_row1[3] = inv_xform.origin.y;

		gv.inv_xform_row2[0] = inv_xform.basis.rows[2][0];
		gv.inv_xform_row2[1] = inv_xform.basis.rows[2][1];
		gv.inv_xform_row2[2] = inv_xform.basis.rows[2][2];
		gv.inv_xform_row2[3] = inv_xform.origin.z;

		gv.half_size_shape[0] = half_size.x;
		gv.half_size_shape[1] = half_size.y;
		gv.half_size_shape[2] = half_size.z;
		gv.half_size_shape[3] = float(CLAMP(vd->shape, 0, 2));

		gv.density_cov_fade_blend[0] = MAX(vd->density, 0.0f);
		gv.density_cov_fade_blend[1] = CLAMP(vd->coverage, 0.0f, 1.0f);
		gv.density_cov_fade_blend[2] = CLAMP(vd->edge_fade, 0.01f, 1.0f);
		gv.density_cov_fade_blend[3] = float(CLAMP(vd->blend_mode, 0, 1));

		Color alb = vd->albedo_color.srgb_to_linear();
		gv.albedo_scale[0] = alb.r;
		gv.albedo_scale[1] = alb.g;
		gv.albedo_scale[2] = alb.b;
		gv.albedo_scale[3] = MAX(vd->noise_scale, 0.05f);

		Vector2 wdir = vd->wind_direction.length_squared() > 1e-6f ? vd->wind_direction.normalized() : Vector2(1.0f, 0.0f);
		gv.wind_detail_shadow[0] = wdir.x * vd->wind_speed * t_sec;
		gv.wind_detail_shadow[1] = wdir.y * vd->wind_speed * t_sec;
		gv.wind_detail_shadow[2] = CLAMP(vd->detail_erosion, 0.0f, 1.0f);
		gv.wind_detail_shadow[3] = vd->cast_shadow ? CLAMP(vd->shadow_strength, 0.0f, 1.0f) : 0.0f;
		gv.shadow_optical[0] = CLAMP(vd->shadow_softness, 0.0f, 1.0f);
		gv.shadow_optical[1] = CLAMP(vd->absorption, 0.05f, 10.0f);
		gv.shadow_optical[2] = CLAMP(vd->anisotropy, -0.8f, 0.95f);
		gv.shadow_optical[3] = CLAMP(vd->emission_threshold, 0.0f, 0.95f);
		Color em_lin = vd->emission_color.srgb_to_linear();
		float em_e = MAX(vd->emission_energy, 0.0f);
		gv.emission_rgb_energy[0] = em_lin.r * em_e;
		gv.emission_rgb_energy[1] = em_lin.g * em_e;
		gv.emission_rgb_energy[2] = em_lin.b * em_e;
		gv.emission_rgb_energy[3] = em_e;
		gv.custom_params[0] = float(mat_slot);
		gv.custom_params[1] = vd->receive_shadow ? 1.0f : 0.0f;
		gv.custom_params[2] = 0.0f;
		gv.custom_params[3] = 0.0f;

		if (vd->blend_mode == 0) {
			add_count++;
			if (vd->cast_shadow && vd->shadow_strength > 0.001f) {
				r_has_shadow_volumes = true;
			}
			if (r_out_aabbs) {
				r_out_aabbs->push_back(world_aabb);
			}
		}
		count++;
	}

	if (add_count == 0) {
		r_has_shadow_volumes = false;
		return 0;
	}

	RD::get_singleton()->buffer_update(volume_ssbo, 0, sizeof(CloudVolumeGPU) * count, gpu_vols);
	return count;
}

void VolumetricCloudsRD::_store_matrix(const Projection &p_mat, float *r_out) {
	for (int i = 0; i < 4; i++) {
		for (int j = 0; j < 4; j++) {
			r_out[i * 4 + j] = p_mat.columns[i][j];
		}
	}
}

void VolumetricCloudsRD::_store_transform(const Transform3D &p_xform, float *r_out) {
	Projection p(p_xform);
	_store_matrix(p, r_out);
}

VolumetricCloudsRD::CloudShadowParams VolumetricCloudsRD::get_shadow_params(const Ref<RenderSceneBuffersRD> &p_render_buffers) const {
	if (p_render_buffers.is_null() || !p_render_buffers->has_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD)) {
		return CloudShadowParams();
	}
	Ref<VolumetricCloudBuffers> cb = p_render_buffers->get_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD);
	if (cb.is_null()) {
		return CloudShadowParams();
	}
	bool sky_ok = cb->shadow_params.active && cb->shadow_params.shadow_map.is_valid();
	bool vol_ok = cb->shadow_params.vol_active && cb->shadow_params.vol_shadow_map.is_valid();
	if (!sky_ok && !vol_ok) {
		return CloudShadowParams();
	}
	return cb->shadow_params;
}

VolumetricCloudsRD::TransparentOcclusionData VolumetricCloudsRD::get_transparent_occlusion_data(const Ref<RenderSceneBuffersRD> &p_render_buffers) const {
	if (p_render_buffers.is_null() || !p_render_buffers->has_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD)) {
		return TransparentOcclusionData();
	}
	Ref<VolumetricCloudBuffers> cb = p_render_buffers->get_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD);
	if (cb.is_null() || !cb->history_valid) {
		return TransparentOcclusionData();
	}
	int idx = cb->history_index;
	if (!cb->history_color[idx].is_valid() || !cb->history_depth[idx].is_valid()) {
		return TransparentOcclusionData();
	}
	TransparentOcclusionData d;
	d.active = true;
	d.color_tex = cb->history_color[idx];
	d.depth_tex = cb->history_depth[idx];
	return d;
}

void VolumetricCloudsRD::render_shadow_map(const RenderDataRD *p_render_data, RID p_cloud_rid, double p_time) {
	if (!p_render_data || p_render_data->render_buffers.is_null()) {
		return;
	}
	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	Ref<VolumetricCloudBuffers> cb;
	if (rb->has_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD)) {
		cb = rb->get_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD);
	}

	static const CloudData standalone_cd = []() {
		CloudData d;
		d.density = 0.0f;
		d.coverage = 0.0f;
		return d;
	}();

	const CloudData *cd = p_cloud_rid.is_valid() ? cloud_owner.get_or_null(p_cloud_rid) : nullptr;
	if (!cd && has_visible_cloud_volumes()) {
		cd = &standalone_cd;
	}
	bool has_sky_cloud = is_sky_cloud_active(p_cloud_rid);
	bool has_shadow_volumes = false;
	LocalVector<AABB> vol_aabbs;
	RID shadow_custom_ad[MAX_CUSTOM_MATERIAL_SLOTS];
	float vol_shadow_max_dist = MAX(GLOBAL_GET_CACHED(float, "rendering/environment/local_volume/shadow_max_distance"), 50.0f);
	int shadow_vol_count = (cd != nullptr) ? _gather_cloud_volumes(p_render_data, p_time, true, has_shadow_volumes, &vol_aabbs, vol_shadow_max_dist, shadow_custom_ad, nullptr) : 0;
	bool need_sky_shadows = has_sky_cloud && cd != nullptr && cd->cast_shadows && cd->shadow_strength > 0.001f;
	bool need_god_rays = has_sky_cloud && cd != nullptr && (cd->god_rays_intensity > 0.001f || cd->god_rays_shadow_darkening > 0.001f) && cd->god_rays_density > 0.001f;
	bool need_vol_shadows = cd != nullptr && has_shadow_volumes && shadow_vol_count > 0 && vol_aabbs.size() > 0;
	if (!cd || (!need_sky_shadows && !need_god_rays && !need_vol_shadows) || p_render_data->reflection_probe.is_valid()) {
		if (cb.is_valid()) {
			cb->shadow_params.active = false;
			cb->shadow_params.inv_size = 0.0f;
			cb->shadow_params.vol_active = false;
			cb->shadow_params.vol_inv_size = 0.0f;
		}
		return;
	}

	_ensure_default_noises();

	if (cb.is_null()) {
		cb.instantiate();
		rb->set_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD, cb);
	}

	// Resolve primary active directional light (Sun or Moon above horizon).
	Vector3 sun_dir = Vector3(0.0f, 0.707f, 0.707f);
	float best_score = -1.0f;
	LightStorage *light_storage = LightStorage::get_singleton();
	if (light_storage && p_render_data->lights) {
		const PagedArray<RID> &lights = *p_render_data->lights;
		for (uint32_t i = 0; i < lights.size(); i++) {
			if (!light_storage->owns_light_instance(lights[i])) {
				continue;
			}
			RID base = light_storage->light_instance_get_base_light(lights[i]);
			if (!base.is_valid() || light_storage->light_get_type(base) != RSE::LIGHT_DIRECTIONAL) {
				continue;
			}
			Transform3D lx = light_storage->light_instance_get_base_transform(lights[i]);
			Vector3 d = lx.basis.xform(Vector3(0.0f, 0.0f, 1.0f)).normalized();
			Color c = light_storage->light_get_color(base).srgb_to_linear();
			float e = light_storage->light_get_param(base, RSE::LIGHT_PARAM_ENERGY);
			float up = CLAMP((d.y + 0.08f) / 0.20f, 0.0f, 1.0f);
			float lum = MAX(c.r * 0.299f + c.g * 0.587f + c.b * 0.114f, 0.05f);
			float score = e * up * lum;
			if (score > best_score) {
				best_score = score;
				sun_dir = d;
			}
		}
	}

	if (sun_dir.y <= 0.01f) {
		cb->shadow_params.active = false;
		cb->shadow_params.inv_size = 0.0f;
		cb->shadow_params.vol_active = false;
		cb->shadow_params.vol_inv_size = 0.0f;
		return;
	}

	TextureStorage *tex_storage = TextureStorage::get_singleton();
	ERR_FAIL_NULL(tex_storage);
	RID weather_rd = default_weather_2d;
	RID shape_rd = default_shape_3d;
	RID detail_rd = default_detail_3d;
	RID default_white_rd = tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	RID hp1_rd = default_white_rd;
	RID hp2_rd = default_white_rd;
	bool has_hp1 = false;
	bool has_hp2 = false;
	if (tex_storage) {
		if (cd->weather_map.is_valid() && tex_storage->owns_texture(cd->weather_map)) {
			RID t = tex_storage->texture_get_rd_texture(cd->weather_map);
			if (t.is_valid()) {
				weather_rd = t;
			}
		}
		if (cd->height_profile_1.is_valid() && tex_storage->owns_texture(cd->height_profile_1)) {
			RID t = tex_storage->texture_get_rd_texture(cd->height_profile_1);
			if (t.is_valid()) {
				hp1_rd = t;
				has_hp1 = true;
			}
		}
		if (cd->height_profile_2.is_valid() && tex_storage->owns_texture(cd->height_profile_2)) {
			RID t = tex_storage->texture_get_rd_texture(cd->height_profile_2);
			if (t.is_valid()) {
				hp2_rd = t;
				has_hp2 = true;
			}
		}
		if (cd->shape_noise.is_valid() && tex_storage->owns_texture(cd->shape_noise)) {
			RID t = tex_storage->texture_get_rd_texture(cd->shape_noise);
			if (t.is_valid()) {
				shape_rd = t;
			}
		}
		if (cd->detail_noise.is_valid() && tex_storage->owns_texture(cd->detail_noise)) {
			RID t = tex_storage->texture_get_rd_texture(cd->detail_noise);
			if (t.is_valid()) {
				detail_rd = t;
			}
		}
	}

	Vector2 wind_dir = cd->wind_direction.length_squared() > 1e-6f ? cd->wind_direction.normalized() : Vector2(1.0f, 0.0f);
	float t_sec = float(p_time);
	float sc = MAX(cd->cloud_scale, 0.005f);

	VolumetricCloudUBO u = {};
	u.sun_direction[0] = sun_dir.x;
	u.sun_direction[1] = sun_dir.y;
	u.sun_direction[2] = sun_dir.z;
	u.coverage = CLAMP(cd->coverage, 0.0f, 1.0f);
	u.density = MAX(cd->density, 0.0f);
	u.cloud_floor = cd->cloud_floor;
	u.cloud_ceiling = MAX(cd->cloud_ceiling, cd->cloud_floor + 50.0f);
	u.cloud_scale = sc;
	u.vertical_noise_detail = MAX(cd->vertical_noise_detail, 0.05f);
	u.detail_erosion = CLAMP(cd->detail_erosion, 0.0f, 1.0f);
	u.detail_inversion_height = MAX(cd->detail_inversion_height, 0.0f);
	u.coverage_density_influence = CLAMP(cd->coverage_density_influence, 0.0f, 1.0f);
	u.curl_strength = MAX(cd->curl_strength, 0.0f);
	u.cloud_type_influence = CLAMP(cd->cloud_type_influence, 0.0f, 1.0f);
	u.cloud_type_scale = MAX(cd->cloud_type_scale, 0.02f);
	u.cloud_type_bias = cd->cloud_type_bias;
	u.cloud_type_contrast = MAX(cd->cloud_type_contrast, 0.1f);
	u.light_absorption = MAX(cd->light_absorption, 0.01f);
	u.wind_offset[0] = wind_dir.x * cd->wind_speed * sc * t_sec;
	u.wind_offset[1] = wind_dir.y * cd->wind_speed * sc * t_sec;
	u.detail_wind_offset[0] = wind_dir.x * cd->detail_wind_speed * sc * t_sec;
	u.detail_wind_offset[1] = wind_dir.y * cd->detail_wind_speed * sc * t_sec;
	u.earth_radius_m = 6371000.0f;
	u.sharpness = CLAMP(cd->sharpness, 0.0f, 1.0f);
	u.weather_map_as_mask = cd->weather_map_as_mask ? 1.0f : 0.0f;
	u.weather_map_world_size = MAX(cd->weather_map_world_size, 100.0f);
	u.has_height_profile_1 = has_hp1 ? 1.0f : 0.0f;
	u.has_height_profile_2 = has_hp2 ? 1.0f : 0.0f;
	u.cloud_volume_count = shadow_vol_count;
	u.sky_cloud_active = has_sky_cloud ? 1.0f : 0.0f;
	u.directional_light_count = 0;

	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &u);

	float dy = MAX(sun_dir.y, 0.12f);
	cb->shadow_params.light_dir = sun_dir;

	// Pass A: Pure 2D high-altitude sky cloud shadow map (R16F).
	if (need_sky_shadows || need_god_rays) {
		int shadow_size = CLAMP(cd->shadow_map_size, 128, 2048);
		cb->ensure_shadow_map(shadow_size);

		float radius = MAX(cd->shadow_coverage_radius, 50.0f);
		float texel_m = (2.0f * radius) / float(shadow_size);
		Vector3 cam_pos = p_render_data->scene_data->cam_transform.origin;
		float t_cam_plane = (u.cloud_floor - cam_pos.y) / dy;
		Vector2 raw_center(cam_pos.x + sun_dir.x * t_cam_plane, cam_pos.z + sun_dir.z * t_cam_plane);
		Vector2 center_xz(Math::floor(raw_center.x / texel_m) * texel_m, Math::floor(raw_center.y / texel_m) * texel_m);

		struct ShadowPushConstant {
			float center_xz[2];
			float radius;
			float strength;
			int32_t shadow_size;
			float pad[3];
		} sp = {
			{ center_xz.x, center_xz.y },
			radius,
			need_sky_shadows ? CLAMP(cd->shadow_strength, 0.0f, 1.0f) : 1.0f,
			shadow_size,
			{ 0.0f, 0.0f, 0.0f }
		};

		rd->draw_command_begin_label("VolumetricCloud: Sky 2D Shadow Map");
		RID sh = shadow_shader.version_get_shader(shadow_shader_version, 0);
		RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
		RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, cb->shadow_map);
		RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ cd->weather_map_as_mask ? linear_clamp_sampler : linear_repeat_sampler, weather_rd }));
		RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_repeat_sampler, shape_rd }));
		RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_repeat_sampler, detail_rd }));
		RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_clamp_sampler, hp1_rd }));
		RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ linear_clamp_sampler, hp2_rd }));

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, shadow_pipelines[0]);
		rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u0, u1, u2, u3, u4, u5, u6), 0);
		rd->compute_list_set_push_constant(cl, &sp, sizeof(sp));
		rd->compute_list_dispatch(cl, (shadow_size + 7) / 8, (shadow_size + 7) / 8, 1);
		rd->compute_list_end();
		rd->draw_command_end_label();

		cb->shadow_params.active = need_sky_shadows;
		cb->shadow_params.shadow_map = cb->shadow_map;
		cb->shadow_params.center_xz = center_xz;
		cb->shadow_params.inv_size = 1.0f / (2.0f * radius);
		cb->shadow_params.cloud_floor = u.cloud_floor;
		cb->shadow_params.cloud_ceiling = u.cloud_ceiling;
		cb->shadow_params.pcf_filter = cd->shadow_pcf_filter;
	} else {
		cb->shadow_params.active = false;
		cb->shadow_params.inv_size = 0.0f;
	}

	// Pass B: Dedicated 3D height-sliced shadow volume (R16F) for LocalVolume3D nodes (configured via Project Settings).
	// Auto-tightly-fitted oblique bounds prevent upward shadow projection, banding, and AABB cutoffs.
	if (need_vol_shadows) {
		int vol_map_size = CLAMP(GLOBAL_GET_CACHED(int, "rendering/environment/local_volume/shadow_map_size"), 64, 512);
		int vol_map_slices = CLAMP(GLOBAL_GET_CACHED(int, "rendering/environment/local_volume/shadow_slices"), 4, 32);
		cb->ensure_vol_shadow_map(vol_map_size, vol_map_slices);

		float vol_min_y = vol_aabbs[0].position.y;
		float vol_max_y = vol_aabbs[0].position.y + vol_aabbs[0].size.y;
		for (uint32_t i = 1; i < vol_aabbs.size(); i++) {
			vol_min_y = MIN(vol_min_y, vol_aabbs[i].position.y);
			vol_max_y = MAX(vol_max_y, vol_aabbs[i].position.y + vol_aabbs[i].size.y);
		}
		vol_max_y = MAX(vol_max_y, vol_min_y + 1.0f);

		// Project all 8 corners of every shadow-casting CloudVolume3D AABB onto y = vol_min_y along (sun_dir.x, dy, sun_dir.z).
		float min_rx = 1e20f, max_rx = -1e20f;
		float min_rz = 1e20f, max_rz = -1e20f;
		for (uint32_t i = 0; i < vol_aabbs.size(); i++) {
			const AABB &ab = vol_aabbs[i];
			for (int c = 0; c < 8; c++) {
				Vector3 corner = ab.get_endpoint(c);
				float t_ref = (vol_min_y - corner.y) / dy;
				float rx = corner.x + sun_dir.x * t_ref;
				float rz = corner.z + sun_dir.z * t_ref;
				min_rx = MIN(min_rx, rx);
				max_rx = MAX(max_rx, rx);
				min_rz = MIN(min_rz, rz);
				max_rz = MAX(max_rz, rz);
			}
		}

		float vol_radius = MAX(0.5f * MAX(max_rx - min_rx, max_rz - min_rz) * 1.12f, 5.0f);
		float vol_texel = (2.0f * vol_radius) / float(vol_map_size);
		Vector2 raw_vc(0.5f * (min_rx + max_rx), 0.5f * (min_rz + max_rz));
		Vector2 vol_center_xz(Math::floor(raw_vc.x / vol_texel) * vol_texel, Math::floor(raw_vc.y / vol_texel) * vol_texel);

		struct VolShadowPushConstant {
			float center_xz[2];
			float radius;
			float vol_min_y;
			float vol_max_y;
			int32_t map_size;
			int32_t map_slices;
			float pad0;
		} vp = {
			{ vol_center_xz.x, vol_center_xz.y },
			vol_radius,
			vol_min_y,
			vol_max_y,
			vol_map_size,
			vol_map_slices,
			0.0f
		};

		rd->draw_command_begin_label("LocalVolume3D: 3D Height-Sliced Shadow Map");
		RID sh = shadow_shader.version_get_shader(shadow_shader_version, 1);
		RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
		RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, cb->vol_shadow_map);
		RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_repeat_sampler, shape_rd }));
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, volume_ssbo);
		Vector<RID> shadow_ad_ids;
		for (int s = 0; s < MAX_CUSTOM_MATERIAL_SLOTS; s++) {
			shadow_ad_ids.push_back(linear_clamp_sampler);
			shadow_ad_ids.push_back(shadow_custom_ad[s]);
		}
		RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, shadow_ad_ids);

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, shadow_pipelines[1]);
		rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u0, u1, u2, u3, u4), 0);
		rd->compute_list_set_push_constant(cl, &vp, sizeof(vp));
		rd->compute_list_dispatch(cl, (vol_map_size + 7) / 8, (vol_map_size + 7) / 8, 1);
		rd->compute_list_end();
		rd->draw_command_end_label();

		cb->shadow_params.vol_active = true;
		cb->shadow_params.vol_shadow_map = cb->vol_shadow_map;
		cb->shadow_params.vol_center_xz = vol_center_xz;
		cb->shadow_params.vol_inv_size = 1.0f / (2.0f * vol_radius);
		cb->shadow_params.vol_min_y = vol_min_y;
		cb->shadow_params.vol_max_y = vol_max_y;
	} else {
		cb->shadow_params.vol_active = false;
		cb->shadow_params.vol_inv_size = 0.0f;
	}
}

bool VolumetricCloudsRD::update_reflection_cache(
		RID p_cloud_rid,
		const Vector3 &p_cam_pos,
		double p_time,
		const Vector3 &p_primary_dir,
		const Color &p_primary_color,
		float p_primary_energy,
		const Vector3 &p_secondary_dir,
		const Color &p_secondary_color,
		float p_secondary_energy) {
	if (!is_sky_cloud_active(p_cloud_rid)) {
		bool was_active = refl_last_cloud_rid.is_valid();
		refl_last_cloud_rid = RID();
		refl_last_cloud_version = 0;
		refl_dirty_counter = 0;
		return was_active;
	}
	const CloudData *cd = cloud_owner.get_or_null(p_cloud_rid);
	if (!cd || (cd->sky_reflection_affect <= 0.0005f && cd->sky_ambient_affect <= 0.0005f)) {
		bool was_active = refl_last_cloud_rid.is_valid();
		refl_last_cloud_rid = RID();
		refl_last_cloud_version = 0;
		refl_dirty_counter = 0;
		return was_active;
	}

	_ensure_default_noises();
	_ensure_refl_octmap();

	TextureStorage *tex_storage = TextureStorage::get_singleton();
	ERR_FAIL_NULL_V(tex_storage, false);
	RID weather_rd = default_weather_2d;
	RID shape_rd = default_shape_3d;
	RID detail_rd = default_detail_3d;
	RID default_white_rd = tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	RID hp1_rd = default_white_rd;
	RID hp2_rd = default_white_rd;
	bool has_hp1 = false;
	bool has_hp2 = false;
	if (cd->weather_map.is_valid() && tex_storage->owns_texture(cd->weather_map)) {
		RID t = tex_storage->texture_get_rd_texture(cd->weather_map);
		if (t.is_valid()) {
			weather_rd = t;
		}
	}
	if (cd->height_profile_1.is_valid() && tex_storage->owns_texture(cd->height_profile_1)) {
		RID t = tex_storage->texture_get_rd_texture(cd->height_profile_1);
		if (t.is_valid()) {
			hp1_rd = t;
			has_hp1 = true;
		}
	}
	if (cd->height_profile_2.is_valid() && tex_storage->owns_texture(cd->height_profile_2)) {
		RID t = tex_storage->texture_get_rd_texture(cd->height_profile_2);
		if (t.is_valid()) {
			hp2_rd = t;
			has_hp2 = true;
		}
	}
	if (cd->shape_noise.is_valid() && tex_storage->owns_texture(cd->shape_noise)) {
		RID t = tex_storage->texture_get_rd_texture(cd->shape_noise);
		if (t.is_valid()) {
			shape_rd = t;
		}
	}
	if (cd->detail_noise.is_valid() && tex_storage->owns_texture(cd->detail_noise)) {
		RID t = tex_storage->texture_get_rd_texture(cd->detail_noise);
		if (t.is_valid()) {
			detail_rd = t;
		}
	}

	AtmosphereRD *atmos = AtmosphereRD::get_singleton();
	bool use_sky_lut = atmos != nullptr && atmos->is_active() && atmos->get_sky_view_lut_rd().is_valid();
	RID sky_lut_rd = use_sky_lut ? atmos->get_sky_view_lut_rd() : tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	bool use_transmittance_lut = atmos != nullptr && atmos->is_active() && atmos->get_transmittance_lut_rd().is_valid();
	RID trans_lut_rd = use_transmittance_lut ? atmos->get_transmittance_lut_rd() : default_white_rd;

	bool light_changed = (1.0f - refl_last_sun_dir.dot(p_primary_dir)) > 1e-4f ||
			Math::abs(refl_last_primary_energy - p_primary_energy) > 1e-3f ||
			!refl_last_primary_color.is_equal_approx(p_primary_color) ||
			(1.0f - refl_last_secondary_dir.dot(p_secondary_dir)) > 1e-4f ||
			Math::abs(refl_last_secondary_energy - p_secondary_energy) > 1e-3f ||
			!refl_last_secondary_color.is_equal_approx(p_secondary_color);
	bool params_or_sun_changed = (refl_last_cloud_rid != p_cloud_rid || refl_last_cloud_version != cd->version || light_changed);
	if (params_or_sun_changed) {
		refl_needs_full_init = true;
		refl_last_cloud_rid = p_cloud_rid;
		refl_last_cloud_version = cd->version;
		refl_last_sun_dir = p_primary_dir;
		refl_last_primary_color = p_primary_color;
		refl_last_primary_energy = p_primary_energy;
		refl_last_secondary_dir = p_secondary_dir;
		refl_last_secondary_color = p_secondary_color;
		refl_last_secondary_energy = p_secondary_energy;
		refl_tile_idx = 0;
		refl_dirty_counter = 0;
	}

	bool cloud_moving = cd->wind_speed > 0.01f;
	bool cam_moving = (p_cam_pos - refl_last_cam_pos).length_squared() > 0.25f;
	refl_last_cam_pos = p_cam_pos;
	if (!refl_needs_full_init && !cloud_moving && !cam_moving && refl_tile_idx == 0) {
		if (refl_blend < 1.0f) {
			// Smoothly finish cross-fading onto the newest completed snapshot once motion stops.
			refl_blend = MIN(refl_blend + 0.5f, 1.0f);
			return true;
		}
		return false;
	}

	if (refl_needs_full_init || refl_tile_idx == 0) {
		// Lock camera position and time for the entire 4-tile cycle so all 4 tiles are 100% coherent (zero tearing).
		refl_cycle_cam_pos = p_cam_pos;
		refl_cycle_time = p_time;
	}

	Vector2 wind_dir = cd->wind_direction.length_squared() > 1e-6f ? cd->wind_direction.normalized() : Vector2(1.0f, 0.0f);
	float t_sec = float(refl_cycle_time);
	float sc = MAX(cd->cloud_scale, 0.005f);

	VolumetricCloudUBO u = {};
	u.cam_pos[0] = refl_cycle_cam_pos.x;
	u.cam_pos[1] = refl_cycle_cam_pos.y;
	u.cam_pos[2] = refl_cycle_cam_pos.z;
	u.time = t_sec;

	u.sun_direction[0] = p_primary_dir.x;
	u.sun_direction[1] = p_primary_dir.y;
	u.sun_direction[2] = p_primary_dir.z;
	u.sun_energy = p_primary_energy;

	u.sun_color[0] = p_primary_color.r;
	u.sun_color[1] = p_primary_color.g;
	u.sun_color[2] = p_primary_color.b;
	// Compensate for skipping high-frequency 3D detail erosion in the low-res reflection cache so
	// cloud coverage/opacity in the sky octmap matches the eroded visual silhouette of the main view.
	const float detail_comp = CLAMP(cd->detail_erosion, 0.0f, 1.0f);
	u.coverage = CLAMP(cd->coverage - detail_comp * 0.16f, 0.0f, 1.0f);

	Color amb_lin = cd->ambient_color.srgb_to_linear();
	u.ambient_color[0] = amb_lin.r;
	u.ambient_color[1] = amb_lin.g;
	u.ambient_color[2] = amb_lin.b;
	u.ambient_sky_affect = CLAMP(cd->ambient_sky_affect, 0.0f, 1.0f);

	u.density = MAX(cd->density * (1.0f - detail_comp * 0.15f), 0.0f);
	u.cloud_floor = cd->cloud_floor;
	u.cloud_ceiling = MAX(cd->cloud_ceiling, cd->cloud_floor + 50.0f);
	u.cloud_scale = sc;

	u.vertical_noise_detail = MAX(cd->vertical_noise_detail, 0.05f);
	// Disable high-frequency 3D detail erosion & curl in the 192x192 reflection cache:
	// eliminates motion shimmering/aliasing AND skips 3D detail texture fetches (faster).
	u.detail_erosion = 0.0f;
	u.detail_inversion_height = MAX(cd->detail_inversion_height, 0.0f);
	u.coverage_density_influence = CLAMP(cd->coverage_density_influence, 0.0f, 1.0f);

	u.curl_strength = 0.0f;
	u.cloud_type_influence = CLAMP(cd->cloud_type_influence, 0.0f, 1.0f);
	u.cloud_type_scale = MAX(cd->cloud_type_scale, 0.02f);
	u.cloud_type_bias = cd->cloud_type_bias;

	u.cloud_type_contrast = MAX(cd->cloud_type_contrast, 0.1f);
	u.light_absorption = MAX(cd->light_absorption, 0.01f);
	u.powder_strength = CLAMP(cd->powder_strength, 0.0f, 1.0f);
	u.anisotropy = CLAMP(cd->anisotropy, 0.0f, 0.95f);

	u.back_anisotropy = CLAMP(cd->back_anisotropy, -0.9f, 0.0f);
	u.multi_scatter_octaves = CLAMP(cd->multi_scatter_octaves, 1, 4);
	u.aerial_perspective_distance = MAX(cd->aerial_perspective_distance, 100.0f);

	u.wind_offset[0] = wind_dir.x * cd->wind_speed * sc * t_sec;
	u.wind_offset[1] = wind_dir.y * cd->wind_speed * sc * t_sec;
	u.detail_wind_offset[0] = wind_dir.x * cd->detail_wind_speed * sc * t_sec;
	u.detail_wind_offset[1] = wind_dir.y * cd->detail_wind_speed * sc * t_sec;

	// Lightweight 24-step march on 192x192 (2x2 = 4 tiles of 96x96 -> ~0.04 ms/frame!).
	u.max_steps = 24;
	u.light_steps = 4;
	u.sky_lut_active = use_sky_lut ? 1.0f : 0.0f;
	u.earth_radius_m = 6371000.0f;

	// Soften cloud edge sharpness in the low-res reflection cache to suppress temporal aliasing.
	u.sharpness = CLAMP(cd->sharpness, 0.0f, 1.0f) * 0.35f;
	u.weather_map_as_mask = cd->weather_map_as_mask ? 1.0f : 0.0f;
	u.weather_map_world_size = MAX(cd->weather_map_world_size, 100.0f);
	u.ambient_occlusion_strength = CLAMP(cd->ambient_occlusion_strength, 0.0f, 1.0f);

	u.silver_lining_intensity = CLAMP(cd->silver_lining_intensity, 0.0f, 2.0f);
	u.has_height_profile_1 = has_hp1 ? 1.0f : 0.0f;
	u.has_height_profile_2 = has_hp2 ? 1.0f : 0.0f;

	u.secondary_light_dir[0] = p_secondary_dir.x;
	u.secondary_light_dir[1] = p_secondary_dir.y;
	u.secondary_light_dir[2] = p_secondary_dir.z;
	u.secondary_light_energy = p_secondary_energy;
	u.secondary_light_color[0] = p_secondary_color.r;
	u.secondary_light_color[1] = p_secondary_color.g;
	u.secondary_light_color[2] = p_secondary_color.b;

	u.atmos_earth_radius_km = (atmos != nullptr) ? atmos->get_parameters().earth_radius_km : 6371.0f;
	u.atmos_thickness_km = (atmos != nullptr) ? atmos->get_parameters().atmosphere_thickness_km : 100.0f;
	u.transmittance_lut_active = use_transmittance_lut ? 1.0f : 0.0f;

	u.sky_baked_size[0] = REFL_OCTMAP_SIZE;
	u.sky_baked_size[1] = REFL_OCTMAP_SIZE;

	constexpr int GRID_DIM = 2; // 2x2 = 4 tiles of 96x96 pixels -> full coherent hemisphere every 4 frames!
	constexpr int TOTAL_TILES = GRID_DIM * GRID_DIM;
	constexpr int TILE_W = REFL_OCTMAP_SIZE / GRID_DIM;
	bool should_dirty_sky = false;

	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	RID baked_sh = sky_baked_shader.version_get_shader(sky_baked_shader_version, 0);

	rd->draw_command_begin_label("VolumetricCloud: Update Triple-Buffered Reflection Cache");
	if (refl_needs_full_init) {
		u.tile_offset[0] = 0;
		u.tile_offset[1] = 0;
		u.tile_size[0] = REFL_OCTMAP_SIZE;
		u.tile_size[1] = REFL_OCTMAP_SIZE;
		rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &u);

		// Raymarch once into slot 0 and copy to slots 1 & 2 instead of raymarching 3x.
		{
			RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
			RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, refl_cloud_octmap[0]);
			RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, sky_lut_rd }));
			RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ cd->weather_map_as_mask ? linear_clamp_sampler : linear_repeat_sampler, weather_rd }));
			RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_repeat_sampler, shape_rd }));
			RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_repeat_sampler, detail_rd }));
			RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ linear_clamp_sampler, hp1_rd }));
			RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_clamp_sampler, hp2_rd }));
			RD::Uniform u8(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 8, Vector<RID>({ linear_clamp_sampler, trans_lut_rd }));

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, sky_baked_pipeline);
			rd->compute_list_bind_uniform_set(cl, usc->get_cache(baked_sh, 0, u0, u1, u2, u3, u4, u5, u6, u7, u8), 0);
			rd->compute_list_dispatch(cl, (REFL_OCTMAP_SIZE + 7) / 8, (REFL_OCTMAP_SIZE + 7) / 8, 1);
			rd->compute_list_end();
		}
		rd->texture_copy(refl_cloud_octmap[0], refl_cloud_octmap[1], Vector3(0, 0, 0), Vector3(0, 0, 0), Vector3(REFL_OCTMAP_SIZE, REFL_OCTMAP_SIZE, 1), 0, 0, 0, 0);
		rd->texture_copy(refl_cloud_octmap[0], refl_cloud_octmap[2], Vector3(0, 0, 0), Vector3(0, 0, 0), Vector3(REFL_OCTMAP_SIZE, REFL_OCTMAP_SIZE, 1), 0, 0, 0, 0);
		refl_needs_full_init = false;
		refl_tile_idx = 0;
		refl_blend = 1.0f;
		refl_dirty_counter = 0;
		should_dirty_sky = true;
	} else {
		int tx = refl_tile_idx % GRID_DIM;
		int ty = refl_tile_idx / GRID_DIM;
		u.tile_offset[0] = tx * TILE_W;
		u.tile_offset[1] = ty * TILE_W;
		u.tile_size[0] = TILE_W;
		u.tile_size[1] = TILE_W;
		rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &u);

		RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
		RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, refl_cloud_octmap[refl_write_slot]);
		RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, sky_lut_rd }));
		RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ cd->weather_map_as_mask ? linear_clamp_sampler : linear_repeat_sampler, weather_rd }));
		RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_repeat_sampler, shape_rd }));
		RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_repeat_sampler, detail_rd }));
		RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ linear_clamp_sampler, hp1_rd }));
		RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_clamp_sampler, hp2_rd }));
		RD::Uniform u8(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 8, Vector<RID>({ linear_clamp_sampler, trans_lut_rd }));

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, sky_baked_pipeline);
		rd->compute_list_bind_uniform_set(cl, usc->get_cache(baked_sh, 0, u0, u1, u2, u3, u4, u5, u6, u7, u8), 0);
		rd->compute_list_dispatch(cl, (TILE_W + 7) / 8, (TILE_W + 7) / 8, 1);
		rd->compute_list_end();

		refl_tile_idx++;
		refl_blend = float(refl_tile_idx) / float(TOTAL_TILES);
		if (refl_tile_idx >= TOTAL_TILES) {
			refl_tile_idx = 0;
			int prev_write = refl_write_slot;
			refl_write_slot = refl_from_slot;
			refl_from_slot = refl_to_slot;
			refl_to_slot = prev_write;
			refl_blend = 0.0f;
		}

		// Smoothly refresh SkyRD every 2 frames while camera moves, or every 8 frames when only wind drifts.
		refl_dirty_counter++;
		uint32_t interval = cam_moving ? 2u : 8u;
		if (refl_dirty_counter >= interval) {
			refl_dirty_counter = 0;
			should_dirty_sky = true;
		}
	}
	rd->draw_command_end_label();

	return should_dirty_sky;
}

void VolumetricCloudsRD::composite_to_sky_octmap(
		RID p_octmap_view,
		const Size2i &p_octmap_size,
		float p_border_size_y,
		float p_exposure_scale,
		RID p_cloud_rid,
		float p_cloud_affect,
		float p_hdr_limit_ratio) {
	if (!is_sky_cloud_active(p_cloud_rid) || p_cloud_affect <= 0.0005f || !p_octmap_view.is_valid() || !refl_cloud_octmap[0].is_valid() || p_octmap_size.x <= 0 || p_octmap_size.y <= 0) {
		return;
	}

	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();

	struct SkyOctmapPushConstant {
		int32_t map_size[2];
		float border_size_y;
		float exposure_scale;
		float blend;
		float cloud_affect;
		float hdr_limit_ratio;
		float pad0;
	} so = {
		{ p_octmap_size.x, p_octmap_size.y },
		p_border_size_y,
		p_exposure_scale,
		CLAMP(refl_blend, 0.0f, 1.0f),
		CLAMP(p_cloud_affect, 0.0f, 1.0f),
		MAX(p_hdr_limit_ratio, 0.0f),
		0.0f
	};

	rd->draw_command_begin_label("VolumetricCloud: Composite Reflection Cache to Sky Octmap");
	RID sh = sky_octmap_shader.version_get_shader(sky_octmap_shader_version, 0);
	RD::Uniform u0(RD::UNIFORM_TYPE_IMAGE, 0, p_octmap_view);
	RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ linear_clamp_sampler, refl_cloud_octmap[refl_from_slot] }));
	RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, refl_cloud_octmap[refl_to_slot] }));

	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, sky_octmap_pipeline);
	rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u0, u1, u2), 0);
	rd->compute_list_set_push_constant(cl, &so, sizeof(so));
	rd->compute_list_dispatch(cl, (p_octmap_size.x + 7) / 8, (p_octmap_size.y + 7) / 8, 1);
	rd->compute_list_end();
	rd->draw_command_end_label();
}

void VolumetricCloudsRD::render(const RenderDataRD *p_render_data, RID p_cloud_rid, bool p_flip_y, double p_time, const RTShadowSettings *p_rt_shadows) {
	if (!is_cloud_active(p_cloud_rid) || !p_render_data || p_render_data->render_buffers.is_null() || p_render_data->reflection_probe.is_valid()) {
		return;
	}

	static const CloudData standalone_cd = []() {
		CloudData d;
		d.density = 0.0f;
		d.coverage = 0.0f;
		return d;
	}();

	const CloudData *cd = p_cloud_rid.is_valid() ? cloud_owner.get_or_null(p_cloud_rid) : nullptr;
	if (!cd) {
		cd = &standalone_cd;
	}
	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	if (!rb->has_internal_texture() || !rb->has_depth_texture()) {
		return;
	}

	_ensure_default_noises();

	Ref<VolumetricCloudBuffers> cb;
	if (rb->has_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD)) {
		cb = rb->get_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD);
	} else {
		cb.instantiate();
		rb->set_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD, cb);
	}

	// Collect directional lights (up to 2: e.g. Sun + Moon) and cloud-overlapping OmniLight3Ds (up to 16).
	struct DirLightCandidate {
		Vector3 dir = Vector3(0.0f, 0.707f, 0.707f);
		Color col = Color(1.0f, 0.96f, 0.90f);
		float energy = 0.0f;
		float score = -1.0f;
	};
	DirLightCandidate dir_lights[2];
	int dir_light_count = 0;

	struct PointLightCandidate {
		Vector3 pos;
		float range = 0.0f;
		Color col_energy;
		float attenuation = 1.0f;
		float score = 0.0f;
	};
	PointLightCandidate point_lights[16];
	int point_light_count = 0;

	bool has_sky_cloud = is_sky_cloud_active(p_cloud_rid);
	bool dummy_shadow = false;
	LocalVector<AABB> vol_aabbs;
	RID custom_ad[MAX_CUSTOM_MATERIAL_SLOTS];
	RID custom_em[MAX_CUSTOM_MATERIAL_SLOTS];
	int volume_count = _gather_cloud_volumes(p_render_data, p_time, false, dummy_shadow, &vol_aabbs, 0.0f, custom_ad, custom_em);
	if (!has_sky_cloud && volume_count == 0) {
		cb->history_valid = false;
		return;
	}

	Vector3 light_cam_pos = p_render_data->scene_data->cam_transform.origin;
	LightStorage *light_storage = LightStorage::get_singleton();
	if (light_storage && p_render_data->lights) {
		const PagedArray<RID> &lights = *p_render_data->lights;
		for (uint32_t i = 0; i < lights.size(); i++) {
			if (!light_storage->owns_light_instance(lights[i])) {
				continue;
			}
			RID base = light_storage->light_instance_get_base_light(lights[i]);
			if (!base.is_valid()) {
				continue;
			}
			RSE::LightType ltype = light_storage->light_get_type(base);
			if (ltype == RSE::LIGHT_DIRECTIONAL) {
				Transform3D lx = light_storage->light_instance_get_base_transform(lights[i]);
				Vector3 d = lx.basis.xform(Vector3(0.0f, 0.0f, 1.0f)).normalized();
				Color c = light_storage->light_get_color(base).srgb_to_linear();
				float e = light_storage->light_get_param(base, RSE::LIGHT_PARAM_ENERGY);
				float up = CLAMP((d.y + 0.08f) / 0.20f, 0.0f, 1.0f);
				float lum = MAX(c.r * 0.299f + c.g * 0.587f + c.b * 0.114f, 0.05f);
				float sc_val = e * up * lum;

				DirLightCandidate cand = { d, c, e, sc_val };
				if (dir_light_count == 0) {
					dir_lights[0] = cand;
					dir_light_count = 1;
				} else if (cand.score > dir_lights[0].score) {
					dir_lights[1] = dir_lights[0];
					dir_lights[0] = cand;
					dir_light_count = 2;
				} else if (dir_light_count == 1 || cand.score > dir_lights[1].score) {
					dir_lights[1] = cand;
					dir_light_count = 2;
				}
			} else if (ltype == RSE::LIGHT_OMNI && has_sky_cloud) {
				if (light_storage->light_is_negative(base)) {
					continue;
				}
				float e = light_storage->light_get_param(base, RSE::LIGHT_PARAM_ENERGY);
				float range = light_storage->light_get_param(base, RSE::LIGHT_PARAM_RANGE);
				if (e <= 0.001f || range <= 0.5f) {
					continue;
				}
				Transform3D lx = light_storage->light_instance_get_base_transform(lights[i]);
				Vector3 pos = lx.origin;
				// Keep OmniLights that overlap the high-altitude sky cloud layer (LocalVolume3Ds use LightStorage SSBO indices directly).
				float horiz_r2 = pos.x * pos.x + pos.z * pos.z;
				float alt_m = pos.y + horiz_r2 / (2.0f * 6371000.0f);
				if (alt_m + range < cd->cloud_floor || alt_m - range > cd->cloud_ceiling) {
					continue;
				}
				Color c = light_storage->light_get_color(base).srgb_to_linear();
				float atten = light_storage->light_get_param(base, RSE::LIGHT_PARAM_ATTENUATION);
				float cam_dist = MAX(pos.distance_to(light_cam_pos), 1.0f);
				float pl_score = (e * range) / cam_dist;
				PointLightCandidate pl = { pos, range, Color(c.r * e, c.g * e, c.b * e, 1.0f), MAX(atten, 0.0f), pl_score };
				if (point_light_count < 16) {
					point_lights[point_light_count++] = pl;
				} else {
					int worst_idx = 0;
					for (int pi = 1; pi < 16; pi++) {
						if (point_lights[pi].score < point_lights[worst_idx].score) {
							worst_idx = pi;
						}
					}
					if (pl.score > point_lights[worst_idx].score) {
						point_lights[worst_idx] = pl;
					}
				}
			}
		}
	}

	Vector3 sun_dir = (dir_light_count > 0) ? dir_lights[0].dir : Vector3(0.0f, 0.707f, 0.707f);
	Color sun_col = (dir_light_count > 0) ? dir_lights[0].col : Color(0.0f, 0.0f, 0.0f);
	float sun_energy = (dir_light_count > 0) ? dir_lights[0].energy : 0.0f;

	Vector3 sec_dir = (dir_light_count > 1) ? dir_lights[1].dir : Vector3(0.0f, -1.0f, 0.0f);
	Color sec_col = (dir_light_count > 1) ? dir_lights[1].col : Color(0.0f, 0.0f, 0.0f);
	float sec_energy = (dir_light_count > 1) ? dir_lights[1].energy : 0.0f;

	// Resolve optional custom noise & height-profile textures (fallback to built-in procedural noises / analytical profiles).
	TextureStorage *tex_storage = TextureStorage::get_singleton();
	ERR_FAIL_NULL(tex_storage);
	RID weather_rd = default_weather_2d;
	RID shape_rd = default_shape_3d;
	RID detail_rd = default_detail_3d;
	RID default_white_rd = tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	RID hp1_rd = default_white_rd;
	RID hp2_rd = default_white_rd;
	bool has_hp1 = false;
	bool has_hp2 = false;
	if (tex_storage) {
		if (cd->weather_map.is_valid() && tex_storage->owns_texture(cd->weather_map)) {
			RID t = tex_storage->texture_get_rd_texture(cd->weather_map);
			if (t.is_valid()) {
				weather_rd = t;
			}
		}
		if (cd->height_profile_1.is_valid() && tex_storage->owns_texture(cd->height_profile_1)) {
			RID t = tex_storage->texture_get_rd_texture(cd->height_profile_1);
			if (t.is_valid()) {
				hp1_rd = t;
				has_hp1 = true;
			}
		}
		if (cd->height_profile_2.is_valid() && tex_storage->owns_texture(cd->height_profile_2)) {
			RID t = tex_storage->texture_get_rd_texture(cd->height_profile_2);
			if (t.is_valid()) {
				hp2_rd = t;
				has_hp2 = true;
			}
		}
		if (cd->shape_noise.is_valid() && tex_storage->owns_texture(cd->shape_noise)) {
			RID t = tex_storage->texture_get_rd_texture(cd->shape_noise);
			if (t.is_valid()) {
				shape_rd = t;
			}
		}
		if (cd->detail_noise.is_valid() && tex_storage->owns_texture(cd->detail_noise)) {
			RID t = tex_storage->texture_get_rd_texture(cd->detail_noise);
			if (t.is_valid()) {
				detail_rd = t;
			}
		}
	}

	// Resolve optional VolumetricFog 3D map for energy-conserving Cloud <-> VolumetricFog compositing.
	RID vfog_rd = tex_storage ? tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE) : RID();
	bool vfog_active = false;
	float vfog_inv_length = 0.0f;
	float vfog_inv_detail_spread = 1.0f;
	float vfog_sky_affect = 1.0f;
	if (rb->has_custom_data(RB_SCOPE_FOG)) {
		Ref<Fog::VolumetricFog> vfog = rb->get_custom_data(RB_SCOPE_FOG);
		if (vfog.is_valid() && vfog->fog_map.is_valid() && vfog->length > 0.0f) {
			vfog_rd = vfog->fog_map;
			vfog_active = true;
			vfog_inv_length = 1.0f / vfog->length;
			vfog_inv_detail_spread = (vfog->spread > 0.0f) ? (1.0f / vfog->spread) : 1.0f;
			if (RendererSceneRenderRD::get_singleton() && p_render_data->environment.is_valid() && RendererSceneRenderRD::get_singleton()->is_environment(p_render_data->environment)) {
				vfog_sky_affect = RendererSceneRenderRD::get_singleton()->environment_get_volumetric_fog_sky_affect(p_render_data->environment);
			}
		}
	}

	// Resolve AtmosphereRD sky-view & transmittance LUTs (if active).
	AtmosphereRD *atmos = AtmosphereRD::get_singleton();
	bool use_sky_lut = atmos != nullptr && atmos->is_active() && atmos->get_sky_view_lut_rd().is_valid();
	RID sky_lut_rd = use_sky_lut ? atmos->get_sky_view_lut_rd() : tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	bool use_transmittance_lut = atmos != nullptr && atmos->is_active() && atmos->get_transmittance_lut_rd().is_valid();
	RID trans_lut_rd = use_transmittance_lut ? atmos->get_transmittance_lut_rd() : default_white_rd;

	Size2i full_size = rb->get_internal_size();
	int res_scale = has_sky_cloud ? cd->resolution_scale : GLOBAL_GET_CACHED(int, "rendering/environment/local_volume/resolution_scale");
	int scale_div = (res_scale == 1) ? 4 : 2;
	Size2i low_size(MAX(full_size.x / scale_div, 1), MAX(full_size.y / scale_div, 1));

	// Camera & reprojection matrices (with Vulkan Y-flip & reverse-Z depth correction).
	Projection correction;
	correction.set_depth_correction(p_flip_y);

	Projection curr_proj = correction * p_render_data->scene_data->view_projection[0];
	Projection inv_proj = curr_proj.inverse();
	Transform3D cam_xform = p_render_data->scene_data->cam_transform;

	Projection prev_proj = correction * p_render_data->scene_data->prev_view_projection[0];
	Projection prev_view_proj = prev_proj * Projection(p_render_data->scene_data->prev_cam_transform.affine_inverse());

	Vector2 wind_dir = cd->wind_direction.length_squared() > 1e-6f ? cd->wind_direction.normalized() : Vector2(1.0f, 0.0f);
	float t_sec = float(p_time);
	float sc = MAX(cd->cloud_scale, 0.005f);

	VolumetricCloudUBO u = {};
	_store_matrix(inv_proj, u.inv_projection);
	_store_transform(cam_xform, u.cam_transform);
	_store_matrix(prev_view_proj, u.prev_view_proj);

	u.cam_pos[0] = cam_xform.origin.x;
	u.cam_pos[1] = cam_xform.origin.y;
	u.cam_pos[2] = cam_xform.origin.z;
	u.time = t_sec;

	u.sun_direction[0] = sun_dir.x;
	u.sun_direction[1] = sun_dir.y;
	u.sun_direction[2] = sun_dir.z;
	u.sun_energy = sun_energy;

	u.sun_color[0] = sun_col.r;
	u.sun_color[1] = sun_col.g;
	u.sun_color[2] = sun_col.b;
	u.coverage = CLAMP(cd->coverage, 0.0f, 1.0f);

	Color amb_lin = cd->ambient_color.srgb_to_linear();
	u.ambient_color[0] = amb_lin.r;
	u.ambient_color[1] = amb_lin.g;
	u.ambient_color[2] = amb_lin.b;
	u.ambient_sky_affect = CLAMP(cd->ambient_sky_affect, 0.0f, 1.0f);

	u.density = MAX(cd->density, 0.0f);
	u.cloud_floor = cd->cloud_floor;
	u.cloud_ceiling = MAX(cd->cloud_ceiling, cd->cloud_floor + 50.0f);
	u.cloud_scale = sc;

	u.vertical_noise_detail = MAX(cd->vertical_noise_detail, 0.05f);
	u.detail_erosion = CLAMP(cd->detail_erosion, 0.0f, 1.0f);
	u.detail_inversion_height = MAX(cd->detail_inversion_height, 0.0f);
	u.coverage_density_influence = CLAMP(cd->coverage_density_influence, 0.0f, 1.0f);

	u.curl_strength = MAX(cd->curl_strength, 0.0f);
	u.cloud_type_influence = CLAMP(cd->cloud_type_influence, 0.0f, 1.0f);
	u.cloud_type_scale = MAX(cd->cloud_type_scale, 0.02f);
	u.cloud_type_bias = cd->cloud_type_bias;

	u.cloud_type_contrast = MAX(cd->cloud_type_contrast, 0.1f);
	u.light_absorption = MAX(cd->light_absorption, 0.01f);
	u.powder_strength = CLAMP(cd->powder_strength, 0.0f, 1.0f);
	u.anisotropy = CLAMP(cd->anisotropy, 0.0f, 0.95f);

	u.back_anisotropy = CLAMP(cd->back_anisotropy, -0.9f, 0.0f);
	u.multi_scatter_octaves = CLAMP(cd->multi_scatter_octaves, 1, 4);
	u.aerial_perspective_distance = MAX(cd->aerial_perspective_distance, 100.0f);
	u.temporal_blend = CLAMP(cd->temporal_blend, 0.0f, 0.98f);

	u.wind_offset[0] = wind_dir.x * cd->wind_speed * sc * t_sec;
	u.wind_offset[1] = wind_dir.y * cd->wind_speed * sc * t_sec;
	u.detail_wind_offset[0] = wind_dir.x * cd->detail_wind_speed * sc * t_sec;
	u.detail_wind_offset[1] = wind_dir.y * cd->detail_wind_speed * sc * t_sec;

	u.render_size[0] = low_size.x;
	u.render_size[1] = low_size.y;
	u.full_size[0] = full_size.x;
	u.full_size[1] = full_size.y;

	u.max_steps = CLAMP(cd->max_steps, 16, 256);
	u.light_steps = CLAMP(cd->light_steps, 2, 16);
	u.frame_index = cb->frame_index;
	u.spatial_denoise_strength = CLAMP(cd->spatial_denoise_strength, 0.0f, 1.0f);

	u.sky_lut_active = use_sky_lut ? 1.0f : 0.0f;
	u.sky_baked_blend = 0.0f;
	u.tile_offset[0] = 0;
	u.tile_offset[1] = 0;
	u.tile_size[0] = 0;
	u.tile_size[1] = 0;
	u.sky_baked_size[0] = cd->sky_baked_resolution;
	u.sky_baked_size[1] = cd->sky_baked_resolution;

	u.history_valid = (cb->history_valid && cb->last_render_mode == cd->render_mode) ? 1.0f : 0.0f;
	u.z_near = p_render_data->scene_data->z_near;
	u.z_far = p_render_data->scene_data->z_far;
	u.earth_radius_m = 6371000.0f;

	u.sharpness = CLAMP(cd->sharpness, 0.0f, 1.0f);
	u.weather_map_as_mask = cd->weather_map_as_mask ? 1.0f : 0.0f;
	u.weather_map_world_size = MAX(cd->weather_map_world_size, 100.0f);
	u.ambient_occlusion_strength = CLAMP(cd->ambient_occlusion_strength, 0.0f, 1.0f);

	u.silver_lining_intensity = CLAMP(cd->silver_lining_intensity, 0.0f, 2.0f);
	u.has_height_profile_1 = has_hp1 ? 1.0f : 0.0f;
	u.has_height_profile_2 = has_hp2 ? 1.0f : 0.0f;

	u.secondary_light_dir[0] = sec_dir.x;
	u.secondary_light_dir[1] = sec_dir.y;
	u.secondary_light_dir[2] = sec_dir.z;
	u.secondary_light_energy = sec_energy;

	u.secondary_light_color[0] = sec_col.r;
	u.secondary_light_color[1] = sec_col.g;
	u.secondary_light_color[2] = sec_col.b;
	u.point_light_count = point_light_count;

	u.atmos_earth_radius_km = (atmos != nullptr) ? atmos->get_parameters().earth_radius_km : 6371.0f;
	u.atmos_thickness_km = (atmos != nullptr) ? atmos->get_parameters().atmosphere_thickness_km : 100.0f;
	u.transmittance_lut_active = use_transmittance_lut ? 1.0f : 0.0f;
	u.rt_shadow_flags = 0u;

	for (int i = 0; i < point_light_count; i++) {
		u.point_light_pos_range[i][0] = point_lights[i].pos.x;
		u.point_light_pos_range[i][1] = point_lights[i].pos.y;
		u.point_light_pos_range[i][2] = point_lights[i].pos.z;
		u.point_light_pos_range[i][3] = point_lights[i].range;
		u.point_light_color_energy[i][0] = point_lights[i].col_energy.r;
		u.point_light_color_energy[i][1] = point_lights[i].col_energy.g;
		u.point_light_color_energy[i][2] = point_lights[i].col_energy.b;
		u.point_light_color_energy[i][3] = point_lights[i].attenuation;
	}

	u.volumetric_fog_enabled = vfog_active ? 1.0f : 0.0f;
	u.volumetric_fog_inv_length = vfog_inv_length;
	u.volumetric_fog_inv_detail_spread = vfog_inv_detail_spread;
	u.volumetric_fog_sky_affect = vfog_sky_affect;

	RID cloud_shadow_rd = (cb->shadow_map.is_valid() && cb->shadow_params.inv_size > 0.0f) ? cb->shadow_map : default_white_rd;
	u.shadow_map_bounds[0] = cb->shadow_params.center_xz.x;
	u.shadow_map_bounds[1] = cb->shadow_params.center_xz.y;
	u.shadow_map_bounds[2] = (cb->shadow_map.is_valid() && cb->shadow_params.inv_size > 0.0f) ? cb->shadow_params.inv_size : 0.0f;
	u.shadow_map_bounds[3] = CLAMP(cd->shadow_strength, 0.0f, 1.0f);
	u.god_rays_intensity = MAX(cd->god_rays_intensity, 0.0f);
	u.god_rays_density = CLAMP(cd->god_rays_density, 0.0f, 4.0f);
	u.god_rays_max_distance = MAX(cd->god_rays_max_distance, 500.0f);
	u.god_rays_threshold = CLAMP(cd->god_rays_threshold, 0.0f, 0.85f);
	bool receive_shadows_global = GLOBAL_GET_CACHED(bool, "rendering/environment/local_volume/receive_shadows");
	RID dir_shadow_rd = (light_storage != nullptr && light_storage->directional_shadow_get_texture().is_valid()) ? light_storage->directional_shadow_get_texture() : default_white_rd;
	RID dir_light_buf = (light_storage != nullptr) ? light_storage->get_directional_light_buffer() : RID();
	bool use_hwrt_shadows = false;
#ifdef RAYTRACING_ENABLED
	if (receive_shadows_global && rt_shadows_supported && raymarch_pipelines[1].is_valid() && p_rt_shadows != nullptr && p_rt_shadows->enabled && p_rt_shadows->hwrt_scene != nullptr && p_rt_shadows->hwrt_scene->is_valid() && light_storage != nullptr && dir_light_buf.is_valid()) {
		use_hwrt_shadows = true;
	}
#endif
	bool has_raster_dir_shadows = receive_shadows_global && light_storage != nullptr && p_render_data->directional_light_count > 0 && light_storage->directional_shadow_get_texture().is_valid() && dir_light_buf.is_valid();
	u.god_rays_shadow_darkening = CLAMP(cd->god_rays_shadow_darkening, 0.0f, 1.0f);
	u.cloud_volume_count = volume_count;
	u.sky_cloud_active = has_sky_cloud ? 1.0f : 0.0f;
	u.directional_light_count = (has_raster_dir_shadows || use_hwrt_shadows) ? MIN(p_render_data->directional_light_count, light_storage->get_max_directional_lights()) : 0;
	if (use_hwrt_shadows) {
		u.rt_shadow_flags = (p_rt_shadows->colored_translucent ? 1u : 0u) | (CLAMP(p_rt_shadows->max_translucent_bounces, 1u, 32u) << 8u);
	}
	_store_transform(cam_xform.affine_inverse(), u.inv_cam_transform);

	// Select top Omni (<=16), Spot (<=8), and Area (<=8) LightStorage SSBO indices overlapping visible LocalVolume3Ds.
	uint32_t local_omni_count = 0;
	uint32_t local_spot_count = 0;
	uint32_t local_area_count = 0;
	if (light_storage != nullptr && vol_aabbs.size() > 0) {
		auto overlaps_volumes = [&](const Vector3 &p_pos, float p_radius) -> bool {
			Vector3 rvec(p_radius, p_radius, p_radius);
			AABB laabb(p_pos - rvec, rvec * 2.0f);
			for (uint32_t vi = 0; vi < vol_aabbs.size(); vi++) {
				if (vol_aabbs[vi].intersects(laabb)) {
					return true;
				}
			}
			return false;
		};

		float omni_scores[16] = {};
		uint32_t total_omni = light_storage->get_omni_light_count();
		for (uint32_t idx = 0; idx < total_omni; idx++) {
			RID li = light_storage->get_omni_light_instance_rid(idx);
			if (!li.is_valid() || !light_storage->owns_light_instance(li)) {
				continue;
			}
			RID base = light_storage->light_instance_get_base_light(li);
			if (!base.is_valid() || light_storage->light_is_negative(base)) {
				continue;
			}
			float e = light_storage->light_get_param(base, RSE::LIGHT_PARAM_ENERGY);
			float range = light_storage->light_get_param(base, RSE::LIGHT_PARAM_RANGE);
			if (e <= 0.001f || range <= 0.05f) {
				continue;
			}
			Vector3 pos = light_storage->light_instance_get_base_transform(li).origin;
			if (!overlaps_volumes(pos, range)) {
				continue;
			}
			float sc_val = (e * range) / MAX(pos.distance_to(light_cam_pos), 1.0f);
			if (local_omni_count < 16) {
				u.local_omni_indices[local_omni_count] = idx;
				omni_scores[local_omni_count] = sc_val;
				local_omni_count++;
			} else {
				uint32_t worst = 0;
				for (uint32_t k = 1; k < 16; k++) {
					if (omni_scores[k] < omni_scores[worst]) {
						worst = k;
					}
				}
				if (sc_val > omni_scores[worst]) {
					u.local_omni_indices[worst] = idx;
					omni_scores[worst] = sc_val;
				}
			}
		}

		float spot_scores[8] = {};
		uint32_t total_spot = light_storage->get_spot_light_count();
		for (uint32_t idx = 0; idx < total_spot; idx++) {
			RID li = light_storage->get_spot_light_instance_rid(idx);
			if (!li.is_valid() || !light_storage->owns_light_instance(li)) {
				continue;
			}
			RID base = light_storage->light_instance_get_base_light(li);
			if (!base.is_valid() || light_storage->light_is_negative(base)) {
				continue;
			}
			float e = light_storage->light_get_param(base, RSE::LIGHT_PARAM_ENERGY);
			float range = light_storage->light_get_param(base, RSE::LIGHT_PARAM_RANGE);
			if (e <= 0.001f || range <= 0.05f) {
				continue;
			}
			Vector3 pos = light_storage->light_instance_get_base_transform(li).origin;
			if (!overlaps_volumes(pos, range)) {
				continue;
			}
			float sc_val = (e * range) / MAX(pos.distance_to(light_cam_pos), 1.0f);
			if (local_spot_count < 8) {
				u.local_spot_indices[local_spot_count] = idx;
				spot_scores[local_spot_count] = sc_val;
				local_spot_count++;
			} else {
				uint32_t worst = 0;
				for (uint32_t k = 1; k < 8; k++) {
					if (spot_scores[k] < spot_scores[worst]) {
						worst = k;
					}
				}
				if (sc_val > spot_scores[worst]) {
					u.local_spot_indices[worst] = idx;
					spot_scores[worst] = sc_val;
				}
			}
		}

		float area_scores[8] = {};
		uint32_t total_area = light_storage->get_area_light_count();
		for (uint32_t idx = 0; idx < total_area; idx++) {
			RID li = light_storage->get_area_light_instance_rid(idx);
			if (!li.is_valid() || !light_storage->owns_light_instance(li)) {
				continue;
			}
			RID base = light_storage->light_instance_get_base_light(li);
			if (!base.is_valid() || light_storage->light_is_negative(base)) {
				continue;
			}
			float e = light_storage->light_get_param(base, RSE::LIGHT_PARAM_ENERGY);
			float range = light_storage->light_get_param(base, RSE::LIGHT_PARAM_RANGE);
			Vector2 area_sz = light_storage->light_area_get_size(base);
			float eff_radius = range + area_sz.length() * 0.5f;
			if (e <= 0.001f || eff_radius <= 0.05f) {
				continue;
			}
			Vector3 pos = light_storage->light_instance_get_base_transform(li).origin;
			if (!overlaps_volumes(pos, eff_radius)) {
				continue;
			}
			float sc_val = (e * eff_radius) / MAX(pos.distance_to(light_cam_pos), 1.0f);
			if (local_area_count < 8) {
				u.local_area_indices[local_area_count] = idx;
				area_scores[local_area_count] = sc_val;
				local_area_count++;
			} else {
				uint32_t worst = 0;
				for (uint32_t k = 1; k < 8; k++) {
					if (area_scores[k] < area_scores[worst]) {
						worst = k;
					}
				}
				if (sc_val > area_scores[worst]) {
					u.local_area_indices[worst] = idx;
					area_scores[worst] = sc_val;
				}
			}
		}
	}

	RID shadow_atlas_rd = default_white_rd;
	bool has_shadow_atlas = false;
	if (light_storage != nullptr && p_render_data->shadow_atlas.is_valid() && light_storage->owns_shadow_atlas(p_render_data->shadow_atlas)) {
		RID sa_tex = light_storage->shadow_atlas_get_texture(p_render_data->shadow_atlas);
		if (sa_tex.is_valid()) {
			shadow_atlas_rd = sa_tex;
			has_shadow_atlas = true;
		}
	}
	RID omni_light_buf = (light_storage != nullptr && light_storage->get_omni_light_buffer().is_valid()) ? light_storage->get_omni_light_buffer() : volume_ssbo;
	RID spot_light_buf = (light_storage != nullptr && light_storage->get_spot_light_buffer().is_valid()) ? light_storage->get_spot_light_buffer() : volume_ssbo;
	RID area_light_buf = (light_storage != nullptr && light_storage->get_area_light_buffer().is_valid()) ? light_storage->get_area_light_buffer() : volume_ssbo;
	RID area_atlas_rd = (tex_storage != nullptr && tex_storage->area_light_atlas_get_texture().is_valid()) ? tex_storage->area_light_atlas_get_texture() : tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);

	u.local_light_counts[0] = (light_storage != nullptr && light_storage->get_omni_light_buffer().is_valid()) ? local_omni_count : 0;
	u.local_light_counts[1] = (light_storage != nullptr && light_storage->get_spot_light_buffer().is_valid()) ? local_spot_count : 0;
	u.local_light_counts[2] = (light_storage != nullptr && light_storage->get_area_light_buffer().is_valid()) ? local_area_count : 0;
	u.local_light_counts[3] = (has_shadow_atlas ? 1u : 0u) | (receive_shadows_global ? 2u : 0u);

	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	RID full_color = rb->get_internal_texture(0);
	RID full_depth = rb->get_depth_texture(0);

	rd->draw_command_begin_label("VolumetricClouds");

	if (cd->render_mode == 0 && has_sky_cloud) {
		// === RENDER_MODE_SKY_BAKED (Ultra-low-cost tiled octahedral mode) ===
		int baked_res = CLAMP(cd->sky_baked_resolution, 256, 2048);
		cb->ensure_sky_baked_buffers(baked_res);

		// Force immediate full refresh if cloud resource, params, or sun changed significantly.
		if (cb->last_cloud_rid != p_cloud_rid || cb->last_cloud_version != cd->version || (1.0f - cb->last_sun_dir.dot(sun_dir)) > 1e-4f) {
			cb->sky_baked_needs_full_init = true;
			cb->last_cloud_rid = p_cloud_rid;
			cb->last_cloud_version = cd->version;
			cb->last_sun_dir = sun_dir;
		}

		int update_frames = CLAMP(cd->sky_baked_update_frames, 1, 64);
		int grid_dim = (update_frames >= 64) ? 8 : ((update_frames >= 16) ? 4 : 1);
		int total_tiles = grid_dim * grid_dim;
		int tile_w = (baked_res + grid_dim - 1) / grid_dim;

		RID baked_sh = sky_baked_shader.version_get_shader(sky_baked_shader_version, 0);

		if (cb->sky_baked_needs_full_init) {
			// Full single-frame prime into both blend slots so clouds appear instantaneously.
			u.tile_offset[0] = 0;
			u.tile_offset[1] = 0;
			u.tile_size[0] = baked_res;
			u.tile_size[1] = baked_res;
			u.sky_baked_size[0] = baked_res;
			u.sky_baked_size[1] = baked_res;
			u.sky_baked_blend = 1.0f;
			rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &u);

			// Raymarch once into slot 0 and copy to slots 1 & 2 instead of raymarching 3x.
			{
				RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
				RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, cb->sky_baked_tex[0]);
				RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, sky_lut_rd }));
				RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ cd->weather_map_as_mask ? linear_clamp_sampler : linear_repeat_sampler, weather_rd }));
				RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_repeat_sampler, shape_rd }));
				RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_repeat_sampler, detail_rd }));
				RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ linear_clamp_sampler, hp1_rd }));
				RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_clamp_sampler, hp2_rd }));
				RD::Uniform u8(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 8, Vector<RID>({ linear_clamp_sampler, trans_lut_rd }));

				RD::ComputeListID cl = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(cl, sky_baked_pipeline);
				rd->compute_list_bind_uniform_set(cl, usc->get_cache(baked_sh, 0, u0, u1, u2, u3, u4, u5, u6, u7, u8), 0);
				rd->compute_list_dispatch(cl, (baked_res + 7) / 8, (baked_res + 7) / 8, 1);
				rd->compute_list_end();
			}
			rd->texture_copy(cb->sky_baked_tex[0], cb->sky_baked_tex[1], Vector3(0, 0, 0), Vector3(0, 0, 0), Vector3(baked_res, baked_res, 1), 0, 0, 0, 0);
			rd->texture_copy(cb->sky_baked_tex[0], cb->sky_baked_tex[2], Vector3(0, 0, 0), Vector3(0, 0, 0), Vector3(baked_res, baked_res, 1), 0, 0, 0, 0);
			cb->sky_baked_needs_full_init = false;
			cb->sky_baked_tile_idx = 0;
		} else {
			// Incremental 1-tile-per-frame update (~0.08 ms!).
			int tx = cb->sky_baked_tile_idx % grid_dim;
			int ty = cb->sky_baked_tile_idx / grid_dim;
			u.tile_offset[0] = tx * tile_w;
			u.tile_offset[1] = ty * tile_w;
			u.tile_size[0] = MIN(tile_w, baked_res - u.tile_offset[0]);
			u.tile_size[1] = MIN(tile_w, baked_res - u.tile_offset[1]);
			u.sky_baked_size[0] = baked_res;
			u.sky_baked_size[1] = baked_res;
			u.sky_baked_blend = float(cb->sky_baked_tile_idx) / float(total_tiles);
			rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &u);

			RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
			RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, cb->sky_baked_tex[cb->sky_baked_write_slot]);
			RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, sky_lut_rd }));
			RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ cd->weather_map_as_mask ? linear_clamp_sampler : linear_repeat_sampler, weather_rd }));
			RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_repeat_sampler, shape_rd }));
			RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_repeat_sampler, detail_rd }));
			RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ linear_clamp_sampler, hp1_rd }));
			RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_clamp_sampler, hp2_rd }));
			RD::Uniform u8(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 8, Vector<RID>({ linear_clamp_sampler, trans_lut_rd }));

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, sky_baked_pipeline);
			rd->compute_list_bind_uniform_set(cl, usc->get_cache(baked_sh, 0, u0, u1, u2, u3, u4, u5, u6, u7, u8), 0);
			rd->compute_list_dispatch(cl, (u.tile_size[0] + 7) / 8, (u.tile_size[1] + 7) / 8, 1);
			rd->compute_list_end();

			cb->sky_baked_tile_idx++;
			if (cb->sky_baked_tile_idx >= total_tiles) {
				cb->sky_baked_tile_idx = 0;
				int prev_write = cb->sky_baked_write_slot;
				cb->sky_baked_write_slot = cb->sky_baked_from_slot;
				cb->sky_baked_from_slot = cb->sky_baked_to_slot;
				cb->sky_baked_to_slot = prev_write;
			}
		}

		// Composite Sky-Baked clouds onto sky pixels.
		RID comp_sh = composite_shader.version_get_shader(composite_shader_version, 0);
		RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
		RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, full_color);
		RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, full_depth }));
		RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp_sampler, cb->sky_baked_tex[cb->sky_baked_from_slot] }));
		RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp_sampler, cb->sky_baked_tex[cb->sky_baked_to_slot] }));
		RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_clamp_sampler, vfog_rd }));
		RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ linear_clamp_sampler, cloud_shadow_rd }));
		RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_clamp_sampler, trans_lut_rd }));

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, composite_pipelines[0]);
		rd->compute_list_bind_uniform_set(cl, usc->get_cache(comp_sh, 0, u0, u1, u2, u3, u4, u5, u6, u7), 0);
		rd->compute_list_dispatch(cl, (full_size.x + 7) / 8, (full_size.y + 7) / 8, 1);
		rd->compute_list_end();
	}

	if ((cd->render_mode != 0 && has_sky_cloud) || volume_count > 0) {
		// === RENDER_MODE_VOLUMETRIC & Ground CloudVolume3D (Real-time 3D + Sub-Pixel Temporal Denoiser) ===
		cb->ensure_volumetric_buffers(low_size);
		u.sky_cloud_active = (cd->render_mode != 0 && has_sky_cloud) ? 1.0f : 0.0f;
		u.history_valid = (cb->history_valid && cb->last_render_mode == cd->render_mode && cb->last_cloud_rid == p_cloud_rid) ? 1.0f : 0.0f;
		rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &u);

		// Pass 1: Physical Beer-Lambert Raymarch (low-res).
		{
			int rm_variant = 0;
			RID rt_scene_set;
			RID rt_texture_set;
#ifdef RAYTRACING_ENABLED
			if (use_hwrt_shadows && volume_count > 0) {
				RID rt_sh = raymarch_shader.version_get_shader(raymarch_shader_version, 1);
				if (rt_sh.is_valid()) {
					rt_scene_set = p_rt_shadows->hwrt_scene->get_scene_uniform_set(rt_sh, 1);
					rt_texture_set = p_rt_shadows->hwrt_scene->get_texture_uniform_set(rt_sh, 2);
					if (rt_scene_set.is_valid() && rt_texture_set.is_valid()) {
						rm_variant = 1;
					} else {
						rt_scene_set = RID();
						rt_texture_set = RID();
					}
				}
			}
#endif
			RID sh = raymarch_shader.version_get_shader(raymarch_shader_version, rm_variant);
			RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
			RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, cb->raw_color);
			RD::Uniform u2(RD::UNIFORM_TYPE_IMAGE, 2, cb->raw_depth);
			RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp_sampler, full_depth }));
			RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp_sampler, sky_lut_rd }));
			RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ cd->weather_map_as_mask ? linear_clamp_sampler : linear_repeat_sampler, weather_rd }));
			RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ linear_repeat_sampler, shape_rd }));
			RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_repeat_sampler, detail_rd }));
			RD::Uniform u8(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 8, Vector<RID>({ linear_clamp_sampler, hp1_rd }));
			RD::Uniform u9(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 9, Vector<RID>({ linear_clamp_sampler, hp2_rd }));
			RD::Uniform u10(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 10, Vector<RID>({ linear_clamp_sampler, trans_lut_rd }));
			RD::Uniform u11(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 11, Vector<RID>({ linear_clamp_sampler, cloud_shadow_rd }));
			RD::Uniform u12(RD::UNIFORM_TYPE_STORAGE_BUFFER, 12, volume_ssbo);
			Vector<RID> ad_ids;
			Vector<RID> em_ids;
			for (int s = 0; s < MAX_CUSTOM_MATERIAL_SLOTS; s++) {
				ad_ids.push_back(linear_clamp_sampler);
				ad_ids.push_back(custom_ad[s]);
				em_ids.push_back(linear_clamp_sampler);
				em_ids.push_back(custom_em[s]);
			}
			RD::Uniform u13(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 13, ad_ids);
			RD::Uniform u14(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 14, em_ids);
			RD::Uniform u15(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 15, Vector<RID>({ linear_clamp_sampler, dir_shadow_rd }));
			RD::Uniform u16(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 16, dir_light_buf.is_valid() ? dir_light_buf : ubo);
			RD::Uniform u17(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 17, Vector<RID>({ linear_clamp_sampler, shadow_atlas_rd }));
			RD::Uniform u18(RD::UNIFORM_TYPE_STORAGE_BUFFER, 18, omni_light_buf);
			RD::Uniform u19(RD::UNIFORM_TYPE_STORAGE_BUFFER, 19, spot_light_buf);
			RD::Uniform u20(RD::UNIFORM_TYPE_STORAGE_BUFFER, 20, area_light_buf);
			RD::Uniform u21(RD::UNIFORM_TYPE_TEXTURE, 21, area_atlas_rd);
			RD::Uniform u22(RD::UNIFORM_TYPE_SAMPLER, 22, linear_clamp_mip_sampler);

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, raymarch_pipelines[rm_variant]);
			rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u0, u1, u2, u3, u4, u5, u6, u7, u8, u9, u10, u11, u12, u13, u14, u15, u16, u17, u18, u19, u20, u21, u22), 0);
			if (rm_variant == 1 && rt_scene_set.is_valid() && rt_texture_set.is_valid()) {
				rd->compute_list_bind_uniform_set(cl, rt_scene_set, 1);
				rd->compute_list_bind_uniform_set(cl, rt_texture_set, 2);
			}
			rd->compute_list_dispatch(cl, (low_size.x + 7) / 8, (low_size.y + 7) / 8, 1);
			rd->compute_list_end();
		}

		// Pass 2: Sub-pixel Catmull-Rom Temporal Resolve + Variance Clipping.
		int prev_idx = cb->history_index;
		int curr_idx = 1 - prev_idx;
		{
			RID sh = temporal_shader.version_get_shader(temporal_shader_version, 0);
			RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
			RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ linear_clamp_sampler, cb->raw_color }));
			RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, cb->raw_depth }));
			RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp_sampler, cb->history_color[prev_idx] }));
			RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp_sampler, cb->history_depth[prev_idx] }));
			RD::Uniform u5(RD::UNIFORM_TYPE_IMAGE, 5, cb->history_color[curr_idx]);
			RD::Uniform u6(RD::UNIFORM_TYPE_IMAGE, 6, cb->history_depth[curr_idx]);

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, temporal_pipeline);
			rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u0, u1, u2, u3, u4, u5, u6), 0);
			rd->compute_list_dispatch(cl, (low_size.x + 7) / 8, (low_size.y + 7) / 8, 1);
			rd->compute_list_end();
		}

		// Pass 3: Depth-Aware Bilateral Upsample + Energy-Conserving Composite.
		{
			RID sh = composite_shader.version_get_shader(composite_shader_version, 1);
			RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
			RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, full_color);
			RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, full_depth }));
			RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp_sampler, cb->history_color[curr_idx] }));
			RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp_sampler, cb->history_depth[curr_idx] }));
			RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_clamp_sampler, vfog_rd }));

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, composite_pipelines[1]);
			rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u0, u1, u2, u3, u4, u5), 0);
			rd->compute_list_dispatch(cl, (full_size.x + 7) / 8, (full_size.y + 7) / 8, 1);
			rd->compute_list_end();
		}

		cb->history_index = curr_idx;
		cb->history_valid = true;
	}

	rd->draw_command_end_label();

	cb->last_render_mode = cd->render_mode;
	cb->last_cloud_rid = p_cloud_rid;
	cb->frame_index++;
}
