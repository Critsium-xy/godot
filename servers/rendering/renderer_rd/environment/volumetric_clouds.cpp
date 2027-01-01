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
#include "core/object/callable_mp.h"
#include "core/os/os.h"
#ifdef RAYTRACING_ENABLED
#include "servers/rendering/renderer_rd/effects/hwrt_scene.h"
#endif
#include "servers/rendering/renderer_rd/environment/atmosphere.h"
#include "servers/rendering/renderer_rd/environment/fog.h"
#include "servers/rendering/renderer_rd/environment/gi.h"
#include "servers/rendering/renderer_rd/renderer_scene_render_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/light_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"
#include "servers/rendering/rendering_server_globals.h"

using namespace RendererRD;

VolumetricCloudsRD *VolumetricCloudsRD::singleton = nullptr;

void VolumetricCloudsRD::_free_rd(RID &r_rid) {
	if (r_rid.is_valid()) {
		RD *rd = RD::get_singleton();
		if (rd) {
			rd->free_rid(r_rid);
		}
		r_rid = RID();
	}
}

// --- Reusable triple-buffered tiled octahedral cache ---

void VolumetricCloudsRD::TiledOctmapCache::ensure(int p_size) {
	if (size == p_size && tex[0].is_valid()) {
		return;
	}
	free_textures();

	size = p_size;
	write_slot = 0;
	from_slot = 1;
	to_slot = 2;
	tile_idx = 0;
	blend = 1.0f;
	needs_full_init = true;

	RD::TextureFormat tf;
	tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	tf.texture_type = RD::TEXTURE_TYPE_2D;
	tf.width = p_size;
	tf.height = p_size;
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;

	RD *rd = RD::get_singleton();
	for (int i = 0; i < 3; i++) {
		tex[i] = rd->texture_create(tf, RD::TextureView());
	}
}

void VolumetricCloudsRD::TiledOctmapCache::free_textures() {
	for (int i = 0; i < 3; i++) {
		_free_rd(tex[i]);
	}
	size = 0;
	write_slot = 0;
	from_slot = 1;
	to_slot = 2;
	tile_idx = 0;
	blend = 1.0f;
	needs_full_init = true;
}

void VolumetricCloudsRD::TiledOctmapCache::rotate_slots() {
	int prev_write = write_slot;
	write_slot = from_slot;
	from_slot = to_slot;
	to_slot = prev_write;
}

// --- Per-viewport buffer management ---

void VolumetricCloudsRD::VolumetricCloudBuffers::ensure_volumetric_buffers(const Size2i &p_size) {
	if (render_size == p_size && raw_color.is_valid() && low_depth.is_valid()) {
		return;
	}
	free_volumetric_buffers();

	render_size = p_size;

	RD::TextureFormat tf_low_depth;
	tf_low_depth.format = RD::DATA_FORMAT_R32_SFLOAT;
	tf_low_depth.texture_type = RD::TEXTURE_TYPE_2D;
	tf_low_depth.width = p_size.x;
	tf_low_depth.height = p_size.y;
	tf_low_depth.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;

	RD::TextureFormat tf_col = tf_low_depth;
	tf_col.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;

	RD::TextureFormat tf_depth = tf_low_depth;
	tf_depth.format = RD::DATA_FORMAT_R32G32_SFLOAT;

	RD *rd = RD::get_singleton();
	low_depth = rd->texture_create(tf_low_depth, RD::TextureView());
	raw_color = rd->texture_create(tf_col, RD::TextureView());
	raw_depth = rd->texture_create(tf_depth, RD::TextureView());
	for (int i = 0; i < 2; i++) {
		history_color[i] = rd->texture_create(tf_col, RD::TextureView());
		history_depth[i] = rd->texture_create(tf_depth, RD::TextureView());
	}
}

void VolumetricCloudsRD::VolumetricCloudBuffers::free_volumetric_buffers() {
	_free_rd(low_depth);
	_free_rd(raw_color);
	_free_rd(raw_depth);
	for (int i = 0; i < 2; i++) {
		_free_rd(history_color[i]);
		_free_rd(history_depth[i]);
	}
	render_size = Size2i();
	history_index = 0;
	history_valid = false;
	last_checkerboard = false;
}

void VolumetricCloudsRD::VolumetricCloudBuffers::ensure_sky_baked_god_rays_buffers(const Size2i &p_size) {
	if (sky_baked_god_rays_size == p_size && sky_baked_god_rays.is_valid() && sky_baked_god_rays_depth.is_valid()) {
		return;
	}
	free_sky_baked_god_rays_buffers();

	sky_baked_god_rays_size = p_size;
	RD *rd = RD::get_singleton();

	RD::TextureFormat tf_col;
	tf_col.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	tf_col.texture_type = RD::TEXTURE_TYPE_2D;
	tf_col.width = p_size.x;
	tf_col.height = p_size.y;
	tf_col.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	sky_baked_god_rays = rd->texture_create(tf_col, RD::TextureView());

	RD::TextureFormat tf_depth = tf_col;
	tf_depth.format = RD::DATA_FORMAT_R32_SFLOAT;
	sky_baked_god_rays_depth = rd->texture_create(tf_depth, RD::TextureView());
}

void VolumetricCloudsRD::VolumetricCloudBuffers::free_sky_baked_god_rays_buffers() {
	_free_rd(sky_baked_god_rays);
	_free_rd(sky_baked_god_rays_depth);
	sky_baked_god_rays_size = Size2i();
}

void VolumetricCloudsRD::VolumetricCloudBuffers::free_sky_baked_buffers() {
	sky_baked.free_textures();
	free_sky_baked_god_rays_buffers();
	sky_baked_fast_preview = false;
	sky_baked_refine_fast = false;
	sky_baked_last_tile_wall_time = -1e9;
	sky_baked_last_frame_wall_time = -1.0;
	sky_baked_cycle_grid_dim = 0;
}

void VolumetricCloudsRD::VolumetricCloudBuffers::ensure_shadow_map(int p_size) {
	if (shadow_map_size == p_size && shadow_map.is_valid()) {
		return;
	}
	free_shadow_map();

	shadow_map_size = p_size;
	RD::TextureFormat tf;
	tf.format = RD::DATA_FORMAT_R16_SFLOAT;
	tf.texture_type = RD::TEXTURE_TYPE_2D;
	tf.width = p_size;
	tf.height = p_size;
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	shadow_map = RD::get_singleton()->texture_create(tf, RD::TextureView());
	shadow_readback_buf = RD::get_singleton()->storage_buffer_create(SHADOW_READBACK_SIZE * SHADOW_READBACK_SIZE * sizeof(float));
	shadow_readback_in_flight = false;
}

void VolumetricCloudsRD::VolumetricCloudBuffers::invalidate_shadow_readback() {
	shadow_readback_in_flight = false;
	shadow_readback_generation++;
	MutexLock lock(shadow_readback_mutex);
	shadow_readback_valid = false;
}

void VolumetricCloudsRD::VolumetricCloudBuffers::free_shadow_map() {
	_free_rd(shadow_map);
	_free_rd(shadow_readback_buf);
	shadow_map_size = 0;
	shadow_map_valid = false;
	shadow_dispatched_this_frame = false;
	shadow_last_update_wall_time = -1e9;
	shadow_last_sim_time = -1e9;
	invalidate_shadow_readback();
	shadow_params.active = false;
	shadow_params.shadow_map = RID();
	shadow_params.inv_size = 0.0f;
}

void VolumetricCloudsRD::VolumetricCloudBuffers::ensure_vol_shadow_map(int p_size, int p_slices) {
	if (vol_shadow_size == p_size && vol_shadow_slices == p_slices && vol_shadow_map.is_valid()) {
		return;
	}
	free_vol_shadow_map();

	vol_shadow_size = p_size;
	vol_shadow_slices = p_slices;
	RD::TextureFormat tf;
	tf.format = RD::DATA_FORMAT_R16_SFLOAT;
	tf.texture_type = RD::TEXTURE_TYPE_3D;
	tf.width = p_size;
	tf.height = p_size;
	tf.depth = p_slices;
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
	vol_shadow_map = RD::get_singleton()->texture_create(tf, RD::TextureView());
}

void VolumetricCloudsRD::VolumetricCloudBuffers::free_vol_shadow_map() {
	_free_rd(vol_shadow_map);
	vol_shadow_size = 0;
	vol_shadow_slices = 0;
	shadow_params.vol_active = false;
	shadow_params.vol_shadow_map = RID();
	shadow_params.vol_inv_size = 0.0f;
}

void VolumetricCloudsRD::VolumetricCloudBuffers::free_buffers() {
	free_volumetric_buffers();
	free_sky_baked_buffers();
	free_shadow_map();
	free_vol_shadow_map();
	shadow_params = CloudShadowParams();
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
		Vector<String> noise_modes = {
			"\n#define MODE_SHAPE_3D\n",
			"\n#define MODE_DETAIL_3D\n",
			"\n#define MODE_WEATHER_2D\n",
			"\n#define MODE_DOWNSAMPLE_3D\n",
		};
		noise_shader.initialize(noise_modes);
		noise_shader_version = noise_shader.version_create();
		for (int i = 0; i < 4; i++) {
			noise_pipelines[i] = rd->compute_pipeline_create(noise_shader.version_get_shader(noise_shader_version, i));
		}
	}

	{
		Vector<String> modes = { "" };

		prepass_shader.initialize(modes);
		prepass_shader_version = prepass_shader.version_create();
		prepass_pipeline = rd->compute_pipeline_create(prepass_shader.version_get_shader(prepass_shader_version, 0));

		sky_baked_shader.initialize(modes);
		sky_baked_shader_version = sky_baked_shader.version_create();
		sky_baked_pipeline = rd->compute_pipeline_create(sky_baked_shader.version_get_shader(sky_baked_shader_version, 0));

		Vector<ShaderRD::VariantDefine> rm_modes;
		rm_modes.push_back(ShaderRD::VariantDefine(0, "", true));
		rm_modes.push_back(ShaderRD::VariantDefine(1, "\n#define ENABLE_RT_SHADOWS\n", false));
		LightStorage *ls = LightStorage::get_singleton();
		uint32_t max_dir_lights = (ls != nullptr && ls->get_max_directional_lights() > 0) ? ls->get_max_directional_lights() : 8;
		radiance_is_array = RendererSceneRenderRD::get_singleton() != nullptr && RendererSceneRenderRD::get_singleton()->is_using_radiance_octmap_array();
		String rm_defines = "\n#define MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS " + itos(max_dir_lights) + "\n";
		if (radiance_is_array) {
			rm_defines += "#define USE_RADIANCE_OCTMAP_ARRAY\n";
		}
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

			Vector<String> probe_modes = {
				"\n#define MODE_TRACE_PROBES\n",
				"\n#define MODE_SMOOTH_PROBES\n",
			};
			gi_probes_shader.initialize(probe_modes, rm_defines);
			gi_probes_shader_version = gi_probes_shader.version_create();
			for (int i = 0; i < 2; i++) {
				RID ps = gi_probes_shader.version_get_shader(gi_probes_shader_version, i);
				if (ps.is_valid()) {
					gi_probes_pipelines[i] = rd->compute_pipeline_create(ps);
				}
			}
		}
#endif

		temporal_shader.initialize(modes);
		temporal_shader_version = temporal_shader.version_create();
		temporal_pipeline = rd->compute_pipeline_create(temporal_shader.version_get_shader(temporal_shader_version, 0));

		denoise_shader.initialize(modes);
		denoise_shader_version = denoise_shader.version_create();
		denoise_pipeline = rd->compute_pipeline_create(denoise_shader.version_get_shader(denoise_shader_version, 0));

		sky_octmap_shader.initialize(modes);
		sky_octmap_shader_version = sky_octmap_shader.version_create();
		sky_octmap_pipeline = rd->compute_pipeline_create(sky_octmap_shader.version_get_shader(sky_octmap_shader_version, 0));
	}

	{
		Vector<String> shadow_modes = { "\n#define MODE_SKY_2D\n", "\n#define MODE_VOLUME_3D\n", "\n#define MODE_SKY_READBACK\n" };
		shadow_shader.initialize(shadow_modes);
		shadow_shader_version = shadow_shader.version_create();
		for (int i = 0; i < 3; i++) {
			shadow_pipelines[i] = rd->compute_pipeline_create(shadow_shader.version_get_shader(shadow_shader_version, i));
		}
	}

	{
		Vector<String> comp_modes = { "\n#define MODE_SKY_BAKED\n", "\n#define MODE_VOLUMETRIC\n", "\n#define MODE_SKY_BAKED_GOD_RAYS\n" };
		composite_shader.initialize(comp_modes);
		composite_shader_version = composite_shader.version_create();
		for (int i = 0; i < 3; i++) {
			composite_pipelines[i] = rd->compute_pipeline_create(composite_shader.version_get_shader(composite_shader_version, i));
		}
	}

	ubo = rd->uniform_buffer_create(sizeof(VolumetricCloudUBO));
	volume_ssbo = rd->storage_buffer_create(sizeof(LocalVolumeGPU) * MAX_LOCAL_VOLUMES);
	shadow_volume_ssbo = rd->storage_buffer_create(sizeof(LocalVolumeGPU) * MAX_LOCAL_VOLUMES);
	{
		Vector<uint8_t> zero_vgi;
		zero_vgi.resize(sizeof(GI::VoxelGIData) * GI::MAX_VOXEL_GI_INSTANCES);
		memset(zero_vgi.ptrw(), 0, zero_vgi.size());
		dummy_voxel_gi_ubo = rd->uniform_buffer_create(zero_vgi.size(), zero_vgi);

		Vector<uint8_t> zero_hddagi;
		zero_hddagi.resize(sizeof(GI::HDDAGIData));
		memset(zero_hddagi.ptrw(), 0, zero_hddagi.size());
		dummy_hddagi_ubo = rd->uniform_buffer_create(zero_hddagi.size(), zero_hddagi);

		probe_job_ssbo = rd->storage_buffer_create(sizeof(ProbeJobGPU) * MAX_LOCAL_VOLUMES);
	}

	RD::SamplerState ss_rep;
	ss_rep.mag_filter = RD::SAMPLER_FILTER_LINEAR;
	ss_rep.min_filter = RD::SAMPLER_FILTER_LINEAR;
	ss_rep.mip_filter = RD::SAMPLER_FILTER_LINEAR;
	ss_rep.max_lod = 1e20f;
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

	for (int i = 0; i < 4; i++) {
		_free_rd(noise_pipelines[i]);
	}
	_free_rd(prepass_pipeline);
	_free_rd(sky_baked_pipeline);
	for (int i = 0; i < 2; i++) {
		_free_rd(raymarch_pipelines[i]);
	}
	for (int i = 0; i < 3; i++) {
		_free_rd(composite_pipelines[i]);
	}
	for (int i = 0; i < 3; i++) {
		_free_rd(shadow_pipelines[i]);
	}
	_free_rd(temporal_pipeline);
	_free_rd(denoise_pipeline);
	for (int i = 0; i < 2; i++) {
		_free_rd(gi_probes_pipelines[i]);
	}
	_free_rd(sky_octmap_pipeline);
	_free_rd(ubo);
	_free_rd(volume_ssbo);
	_free_rd(shadow_volume_ssbo);
	_free_rd(dummy_voxel_gi_ubo);
	_free_rd(dummy_hddagi_ubo);
	_free_rd(probe_job_ssbo);
	_free_rd(probe_history_atlas_3d);
	_free_rd(probe_filtered_atlas_3d);
	for (int i = 0; i < MAX_LOCAL_VOLUMES; i++) {
		probe_slot_used[i] = false;
	}
	_free_rd(linear_repeat_sampler);
	_free_rd(linear_clamp_sampler);
	_free_rd(linear_clamp_mip_sampler);
	for (int i = 0; i < SHAPE_3D_MIP_LEVELS; i++) {
		_free_rd(default_shape_3d_mips[i]);
	}
	_free_rd(default_shape_3d);
	_free_rd(default_detail_3d);
	_free_rd(default_weather_2d);

	for (KeyValue<RID, ReflectionCacheEntry> &E : refl_caches) {
		E.value.octmap.free_textures();
	}
	refl_caches.clear();

	LocalVector<RID> vol_rids = volume_owner.get_owned_list();
	for (const RID &r : vol_rids) {
		_free_volume_baked_textures(volume_owner.get_or_null(r));
	}

	auto free_shader = [](auto &p_sh, RID &r_ver) {
		if (r_ver.is_valid()) {
			p_sh.version_free(r_ver);
			r_ver = RID();
		}
	};
	free_shader(noise_shader, noise_shader_version);
	free_shader(prepass_shader, prepass_shader_version);
	free_shader(sky_baked_shader, sky_baked_shader_version);
	free_shader(raymarch_shader, raymarch_shader_version);
	free_shader(temporal_shader, temporal_shader_version);
	free_shader(denoise_shader, denoise_shader_version);
	free_shader(gi_probes_shader, gi_probes_shader_version);
	free_shader(composite_shader, composite_shader_version);
	free_shader(shadow_shader, shadow_shader_version);
	free_shader(sky_octmap_shader, sky_octmap_shader_version);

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

	// 1. Shape 3D (128^3 RGBA8 with 4 mipmap levels: 128, 64, 32, 16 for cache-friendly shadow/coarse marches)
	{
		constexpr int S = 128;
		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R8G8B8A8_UNORM;
		tf.texture_type = RD::TEXTURE_TYPE_3D;
		tf.width = S;
		tf.height = S;
		tf.depth = S;
		tf.mipmaps = SHAPE_3D_MIP_LEVELS;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;
		default_shape_3d = rd->texture_create(tf, RD::TextureView());

		for (int m = 0; m < SHAPE_3D_MIP_LEVELS; m++) {
			default_shape_3d_mips[m] = rd->texture_create_shared_from_slice(RD::TextureView(), default_shape_3d, 0, m, 1, RD::TEXTURE_SLICE_3D);
		}

		{
			RD::Uniform u(RD::UNIFORM_TYPE_IMAGE, 0, default_shape_3d_mips[0]);
			RID sh = noise_shader.version_get_shader(noise_shader_version, 0);
			int32_t pc[4] = { S, 0, 0, 0 };

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, noise_pipelines[0]);
			rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u), 0);
			rd->compute_list_set_push_constant(cl, pc, sizeof(pc));
			rd->compute_list_dispatch(cl, S / 4, S / 4, S / 4);
			rd->compute_list_end();
		}

		RID ds_sh = noise_shader.version_get_shader(noise_shader_version, 3);
		for (int m = 1; m < SHAPE_3D_MIP_LEVELS; m++) {
			int mip_size = S >> m;
			RD::Uniform u0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ linear_repeat_sampler, default_shape_3d_mips[m - 1] }));
			RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, default_shape_3d_mips[m]);
			int32_t pc[4] = { mip_size, 0, 0, 0 };

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, noise_pipelines[3]);
			rd->compute_list_bind_uniform_set(cl, usc->get_cache(ds_sh, 0, u0, u1), 0);
			rd->compute_list_set_push_constant(cl, pc, sizeof(pc));
			rd->compute_list_dispatch(cl, (mip_size + 3) / 4, (mip_size + 3) / 4, (mip_size + 3) / 4);
			rd->compute_list_end();
		}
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

RID VolumetricCloudsRD::allocate_rid() {
	return cloud_owner.allocate_rid();
}

void VolumetricCloudsRD::initialize_rid(RID p_rid) {
	cloud_owner.initialize_rid(p_rid, CloudData());
}

void VolumetricCloudsRD::free_rid(RID p_rid) {
	if (cloud_owner.owns(p_rid)) {
		cloud_owner.free(p_rid);
		for (KeyValue<RID, ReflectionCacheEntry> &E : refl_caches) {
			if (E.value.last_cloud_rid == p_rid) {
				E.value.last_cloud_rid = RID();
				E.value.last_cloud_version = 0;
				E.value.octmap.free_textures();
			}
		}
	}
}

static bool _cloud_visual_params_changed(const RenderingServerTypes::VolumetricCloudParams &a, const RenderingServerTypes::VolumetricCloudParams &b) {
	// Exclude animation / cadence-only parameters (wind_speed, detail_wind_speed, wind_direction,
	// sky_baked_update_frames) so changing them at runtime (e.g. timelapse) never triggers a
	// jarring full sky-baked re-init and low-step preview flash.
	return a.enabled != b.enabled ||
			a.render_mode != b.render_mode ||
			a.coverage != b.coverage ||
			a.density != b.density ||
			a.sharpness != b.sharpness ||
			a.cloud_floor != b.cloud_floor ||
			a.cloud_ceiling != b.cloud_ceiling ||
			a.cloud_scale != b.cloud_scale ||
			a.weather_noise_scale != b.weather_noise_scale ||
			a.shape_noise_scale != b.shape_noise_scale ||
			a.detail_noise_scale != b.detail_noise_scale ||
			a.vertical_noise_detail != b.vertical_noise_detail ||
			a.detail_erosion != b.detail_erosion ||
			a.detail_inversion_height != b.detail_inversion_height ||
			a.coverage_density_influence != b.coverage_density_influence ||
			a.curl_strength != b.curl_strength ||
			a.cloud_type_influence != b.cloud_type_influence ||
			a.cloud_type_scale != b.cloud_type_scale ||
			a.cloud_type_bias != b.cloud_type_bias ||
			a.cloud_type_contrast != b.cloud_type_contrast ||
			a.weather_map_as_mask != b.weather_map_as_mask ||
			a.weather_map_world_size != b.weather_map_world_size ||
			a.light_absorption != b.light_absorption ||
			a.powder_strength != b.powder_strength ||
			a.anisotropy != b.anisotropy ||
			a.back_anisotropy != b.back_anisotropy ||
			a.multi_scatter_octaves != b.multi_scatter_octaves ||
			a.ambient_occlusion_strength != b.ambient_occlusion_strength ||
			a.silver_lining_intensity != b.silver_lining_intensity ||
			a.ambient_color != b.ambient_color ||
			a.ambient_sky_affect != b.ambient_sky_affect ||
			a.aerial_perspective_distance != b.aerial_perspective_distance ||
			a.sky_baked_resolution != b.sky_baked_resolution ||
			a.max_steps != b.max_steps ||
			a.light_steps != b.light_steps ||
			a.weather_map != b.weather_map ||
			a.height_profile_1 != b.height_profile_1 ||
			a.height_profile_2 != b.height_profile_2 ||
			a.shape_noise != b.shape_noise ||
			a.detail_noise != b.detail_noise;
}

void VolumetricCloudsRD::set_parameters(RID p_rid, const RenderingServerTypes::VolumetricCloudParams &p_params) {
	CloudData *cd = cloud_owner.get_or_null(p_rid);
	ERR_FAIL_NULL(cd);
	const bool visual_changed = _cloud_visual_params_changed(*cd, p_params);
	static_cast<RenderingServerTypes::VolumetricCloudParams &>(*cd) = p_params;
	if (visual_changed) {
		cd->version++;
	}
}

RID VolumetricCloudsRD::allocate_volume_rid() {
	return volume_owner.allocate_rid();
}

void VolumetricCloudsRD::initialize_volume_rid(RID p_rid) {
	volume_owner.initialize_rid(p_rid, LocalVolumeData());
}

void VolumetricCloudsRD::_free_volume_baked_textures(LocalVolumeData *p_vd) {
	if (!p_vd) {
		return;
	}
	_free_rd(p_vd->baked_albedo_density_3d);
	_free_rd(p_vd->baked_emission_3d);
	p_vd->baked_res = 0;
	p_vd->baked_material = RID();
	p_vd->baked_version = 0;
	p_vd->baked_time = -1.0;
}

void VolumetricCloudsRD::_ensure_probe_atlases() {
	if (probe_history_atlas_3d.is_valid() && probe_filtered_atlas_3d.is_valid()) {
		return;
	}
	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	RD::TextureFormat tf;
	tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	tf.texture_type = RD::TEXTURE_TYPE_3D;
	tf.width = GI_PROBE_RES;
	tf.height = GI_PROBE_RES;
	tf.depth = GI_PROBE_RES * MAX_LOCAL_VOLUMES;
	tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT;

	probe_history_atlas_3d = rd->texture_create(tf, RD::TextureView());
	probe_filtered_atlas_3d = rd->texture_create(tf, RD::TextureView());
	rd->texture_clear(probe_history_atlas_3d, Color(0.0f, 0.0f, 0.0f, 0.0f), 0, 1, 0, 1);
	rd->texture_clear(probe_filtered_atlas_3d, Color(0.0f, 0.0f, 0.0f, 0.0f), 0, 1, 0, 1);
}

int VolumetricCloudsRD::_alloc_probe_slot() {
	for (int i = 0; i < MAX_LOCAL_VOLUMES; i++) {
		if (!probe_slot_used[i]) {
			probe_slot_used[i] = true;
			return i;
		}
	}
	// All 32 slots occupied: evict the least-recently-used off-screen volume's slot.
	uint32_t cur_frame = probe_frame_counter + 1u;
	LocalVolumeData *lru_victim = nullptr;
	uint32_t oldest_age = 0;
	LocalVector<RID> rids = volume_owner.get_owned_list();
	for (const RID &r : rids) {
		LocalVolumeData *vd = volume_owner.get_or_null(r);
		if (!vd || vd->rt_gi_slot < 0 || vd->rt_gi_last_frame == cur_frame) {
			continue;
		}
		uint32_t age = cur_frame - vd->rt_gi_last_frame;
		if (!lru_victim || age > oldest_age) {
			lru_victim = vd;
			oldest_age = age;
		}
	}
	if (lru_victim) {
		int reused_slot = lru_victim->rt_gi_slot;
		lru_victim->rt_gi_slot = -1;
		lru_victim->rt_gi_frames = 0;
		lru_victim->rt_gi_last_frame = 0;
		return reused_slot;
	}
	return -1;
}

void VolumetricCloudsRD::_free_probe_slot(int p_slot) {
	if (p_slot >= 0 && p_slot < MAX_LOCAL_VOLUMES) {
		probe_slot_used[p_slot] = false;
	}
}

void VolumetricCloudsRD::free_volume_rid(RID p_rid) {
	if (volume_owner.owns(p_rid)) {
		LocalVolumeData *vd = volume_owner.get_or_null(p_rid);
		if (vd) {
			_free_probe_slot(vd->rt_gi_slot);
			vd->rt_gi_slot = -1;
			_free_volume_baked_textures(vd);
		}
		volume_owner.free(p_rid);
	}
}

void VolumetricCloudsRD::set_volume_transform(RID p_rid, const Transform3D &p_transform) {
	LocalVolumeData *vd = volume_owner.get_or_null(p_rid);
	if (vd) {
		vd->transform = p_transform;
	}
}

void VolumetricCloudsRD::set_volume_visible(RID p_rid, bool p_visible) {
	LocalVolumeData *vd = volume_owner.get_or_null(p_rid);
	if (vd) {
		vd->visible = p_visible;
		if (!p_visible && vd->rt_gi_slot >= 0) {
			_free_probe_slot(vd->rt_gi_slot);
			vd->rt_gi_slot = -1;
			vd->rt_gi_frames = 0;
			vd->rt_gi_last_frame = 0;
		}
	}
}

void VolumetricCloudsRD::set_volume_scenario(RID p_rid, RID p_scenario) {
	LocalVolumeData *vd = volume_owner.get_or_null(p_rid);
	if (vd) {
		vd->scenario = p_scenario;
	}
}

void VolumetricCloudsRD::set_volume_parameters(RID p_rid, const RenderingServerTypes::LocalVolumeParams &p_params) {
	LocalVolumeData *vd = volume_owner.get_or_null(p_rid);
	if (!vd) {
		return;
	}
	RID old_mat = vd->material;
	static_cast<RenderingServerTypes::LocalVolumeParams &>(*vd) = p_params;
	if (old_mat != vd->material && !vd->material.is_valid()) {
		_free_volume_baked_textures(vd);
	}
	if ((vd->blend_mode != 0 || !vd->receive_gi) && vd->rt_gi_slot >= 0) {
		_free_probe_slot(vd->rt_gi_slot);
		vd->rt_gi_slot = -1;
		vd->rt_gi_frames = 0;
		vd->rt_gi_last_frame = 0;
	}
}

bool VolumetricCloudsRD::is_sky_cloud_active(RID p_cloud_rid) const {
	if (!initialized || !p_cloud_rid.is_valid()) {
		return false;
	}
	const CloudData *cd = cloud_owner.get_or_null(p_cloud_rid);
	return cd != nullptr && cd->enabled && cd->density > 0.0001f && cd->coverage > 0.0001f;
}

bool VolumetricCloudsRD::has_visible_local_volumes() const {
	if (!initialized || volume_owner.get_rid_count() == 0) {
		return false;
	}
	LocalVector<RID> rids = volume_owner.get_owned_list();
	for (const RID &r : rids) {
		const LocalVolumeData *vd = volume_owner.get_or_null(r);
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
	return has_visible_local_volumes() || is_sky_cloud_active(p_cloud_rid);
}

bool VolumetricCloudsRD::is_sky_ibl_active(RID p_cloud_rid) const {
	if (!is_sky_cloud_active(p_cloud_rid)) {
		return false;
	}
	return get_sky_reflection_affect(p_cloud_rid) > 0.0005f || get_sky_ambient_affect(p_cloud_rid) > 0.0005f;
}

float VolumetricCloudsRD::get_sky_reflection_affect(RID p_cloud_rid) const {
	const CloudData *cd = cloud_owner.get_or_null(p_cloud_rid);
	return (cd && cd->sky_ibl_enabled) ? CLAMP(cd->sky_reflection_affect, 0.0f, 1.0f) : 0.0f;
}

float VolumetricCloudsRD::get_sky_ambient_affect(RID p_cloud_rid) const {
	const CloudData *cd = cloud_owner.get_or_null(p_cloud_rid);
	return (cd && cd->sky_ibl_enabled) ? CLAMP(cd->sky_ambient_affect, 0.0f, 1.0f) : 0.0f;
}

void VolumetricCloudsRD::mark_inactive(const Ref<RenderSceneBuffersRD> &p_render_buffers, bool p_clear_shadows) const {
	if (p_render_buffers.is_null() || !p_render_buffers->has_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD)) {
		return;
	}
	Ref<VolumetricCloudBuffers> cb = p_render_buffers->get_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD);
	if (cb.is_null()) {
		return;
	}
	cb->history_valid = false;
	if (p_clear_shadows) {
		cb->shadow_params.active = false;
		cb->shadow_params.inv_size = 0.0f;
		cb->shadow_params.vol_active = false;
		cb->shadow_params.vol_inv_size = 0.0f;
		cb->shadow_params.clear_local_vol_shadows();
		cb->invalidate_shadow_readback();
	}
}

int VolumetricCloudsRD::select_directional_lights(const RenderDataRD *p_render_data, DirectionalLightPick r_out[2], bool p_skip_sky_only, bool p_skip_light_only, bool p_apply_exposure) {
	r_out[0] = DirectionalLightPick();
	r_out[1] = DirectionalLightPick();
	r_out[1].dir = Vector3(0.0f, -1.0f, 0.0f);

	LightStorage *light_storage = LightStorage::get_singleton();
	if (!light_storage || !p_render_data || !p_render_data->lights) {
		return 0;
	}

	const bool physical_units = RendererSceneRenderRD::get_singleton() && RendererSceneRenderRD::get_singleton()->is_using_physical_light_units();
	float exposure_norm = 1.0f;
	if (p_apply_exposure && p_render_data->camera_attributes.is_valid() && RSG::camera_attributes) {
		exposure_norm = RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes);
	}

	int count = 0;
	const PagedArray<RID> &lights = *p_render_data->lights;
	for (uint32_t i = 0; i < lights.size(); i++) {
		if (!light_storage->owns_light_instance(lights[i])) {
			continue;
		}
		RID base = light_storage->light_instance_get_base_light(lights[i]);
		if (!base.is_valid() || light_storage->light_get_type(base) != RSE::LIGHT_DIRECTIONAL) {
			continue;
		}
		if (light_storage->light_is_negative(base)) {
			continue;
		}
		RSE::LightDirectionalSkyMode sky_mode = light_storage->light_directional_get_sky_mode(base);
		if (p_skip_sky_only && sky_mode == RSE::LIGHT_DIRECTIONAL_SKY_MODE_SKY_ONLY) {
			continue;
		}
		if (p_skip_light_only && sky_mode == RSE::LIGHT_DIRECTIONAL_SKY_MODE_LIGHT_ONLY) {
			continue;
		}

		float e = light_storage->light_get_param(base, RSE::LIGHT_PARAM_ENERGY);
		if (physical_units) {
			e *= light_storage->light_get_param(base, RSE::LIGHT_PARAM_INTENSITY);
		}
		e *= exposure_norm;
		if (e <= 0.0001f) {
			continue;
		}

		Transform3D lx = light_storage->light_instance_get_base_transform(lights[i]);
		Vector3 d = lx.basis.xform(Vector3(0.0f, 0.0f, 1.0f)).normalized();
		Color c = light_storage->light_get_color(base).srgb_to_linear();
		float up = CLAMP((d.y + 0.08f) / 0.20f, 0.0f, 1.0f);
		float lum = MAX(c.r * 0.299f + c.g * 0.587f + c.b * 0.114f, 0.05f);
		float sc = e * up * lum;

		DirectionalLightPick cand = { d, c, e, sc };
		if (count == 0) {
			r_out[0] = cand;
			count = 1;
		} else if (cand.score > r_out[0].score) {
			r_out[1] = r_out[0];
			r_out[0] = cand;
			count = 2;
		} else if (count == 1 || cand.score > r_out[1].score) {
			r_out[1] = cand;
			count = 2;
		}
	}
	return count;
}

int VolumetricCloudsRD::_gather_local_volumes(const RenderDataRD *p_render_data, double p_time, bool p_for_shadow, bool &r_has_shadow_volumes, LocalVector<AABB> *r_out_aabbs, float p_max_shadow_distance, RID *r_custom_ad, RID *r_custom_em, bool p_use_hwrt_gi, LocalVector<ProbeJobGPU> *r_probe_jobs) {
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
	RID target_ssbo = p_for_shadow ? shadow_volume_ssbo : volume_ssbo;
	if (!initialized || volume_owner.get_rid_count() == 0 || !target_ssbo.is_valid()) {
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
	LocalVolumeGPU gpu_vols[MAX_LOCAL_VOLUMES];
	int count = 0;
	int add_count = 0;
	int custom_slot_count = 0;
	float t_sec = float(p_time);
	Fog *fog_singleton = Fog::get_singleton();

	for (const RID &r : rids) {
		if (count >= MAX_LOCAL_VOLUMES) {
			break;
		}
		LocalVolumeData *vd = volume_owner.get_or_null(r);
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

		Vector3 half_size = Vector3(MAX(vd->size.x, 0.01f), MAX(vd->size.y, 0.01f), MAX(vd->size.z, 0.01f)) * 0.5f;
		AABB world_aabb;
		if ((!p_for_shadow && frustum_planes.size() == 6) || use_shadow_dist_cull || (r_out_aabbs != nullptr && vd->blend_mode == 0)) {
			world_aabb = vd->transform.xform(AABB(-half_size, half_size * 2.0f));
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

		// Optional local object-space 3D baking for custom FogMaterial / ShaderMaterial (shader_type fog).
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
				bool bake_ok = (vd->baked_material == vd->material && vd->baked_albedo_density_3d.is_valid() && vd->baked_emission_3d.is_valid());
				if (needs_bake) {
					bake_ok = fog_singleton->bake_fog_material_to_local_3d(vd->material, vd->transform, vd->size, vd->shape, vd->baked_albedo_density_3d, vd->baked_emission_3d, res, p_time);
					if (bake_ok) {
						vd->baked_material = vd->material;
						vd->baked_version = mat_ver;
						vd->baked_transform = vd->transform;
						vd->baked_size = vd->size;
						vd->baked_shape = vd->shape;
						vd->baked_time = p_time;
					} else {
						_free_volume_baked_textures(vd);
					}
				}
				if (bake_ok && vd->baked_albedo_density_3d.is_valid() && vd->baked_emission_3d.is_valid()) {
					mat_slot = custom_slot_count++;
					if (r_custom_ad) {
						r_custom_ad[mat_slot] = vd->baked_albedo_density_3d;
					}
					if (r_custom_em) {
						r_custom_em[mat_slot] = vd->baked_emission_3d;
					}
				}
			} else if (vd->baked_albedo_density_3d.is_valid() || vd->baked_emission_3d.is_valid()) {
				// Material replaced with a non-fog material: free stale baked 3D textures.
				_free_volume_baked_textures(vd);
			}
		}

		Transform3D inv_xform = vd->transform.affine_inverse();
		LocalVolumeGPU &gv = gpu_vols[count];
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
		gv.custom_params[2] = vd->receive_gi ? 1.0f : 0.0f;
		int gi_slot = -1;
		if (!p_for_shadow && vd->blend_mode == 0) {
			if (p_use_hwrt_gi && vd->receive_gi && r_probe_jobs != nullptr) {
				uint32_t cur_probe_frame = probe_frame_counter + 1u;
				if (vd->rt_gi_slot < 0) {
					vd->rt_gi_slot = _alloc_probe_slot();
					vd->rt_gi_frames = 0;
				}
				gi_slot = vd->rt_gi_slot;
				if (gi_slot >= 0) {
					bool stale = (vd->rt_gi_frames > 0) && (cur_probe_frame - vd->rt_gi_last_frame > 1u);
					bool moved = (vd->rt_gi_frames > 0) && !stale &&
							(vd->transform.origin.distance_squared_to(vd->rt_gi_last_transform.origin) > 0.0025f ||
									!vd->transform.basis.is_equal_approx(vd->rt_gi_last_transform.basis) ||
									!vd->size.is_equal_approx(vd->rt_gi_last_size));
					if (stale) {
						vd->rt_gi_frames = 0;
					} else if (moved) {
						vd->rt_gi_frames = MIN(vd->rt_gi_frames, 2u);
					}
					float history_blend = (vd->rt_gi_frames == 0) ? 0.0f : MIN(1.0f - 1.0f / float(vd->rt_gi_frames + 1u), 0.94f);
					vd->rt_gi_frames = MIN(vd->rt_gi_frames + 1u, 24u);
					vd->rt_gi_last_frame = cur_probe_frame;
					vd->rt_gi_last_transform = vd->transform;
					vd->rt_gi_last_size = vd->size;

					ProbeJobGPU job = {};
					job.l2w_row0[0] = vd->transform.basis.rows[0][0];
					job.l2w_row0[1] = vd->transform.basis.rows[0][1];
					job.l2w_row0[2] = vd->transform.basis.rows[0][2];
					job.l2w_row0[3] = vd->transform.origin.x;
					job.l2w_row1[0] = vd->transform.basis.rows[1][0];
					job.l2w_row1[1] = vd->transform.basis.rows[1][1];
					job.l2w_row1[2] = vd->transform.basis.rows[1][2];
					job.l2w_row1[3] = vd->transform.origin.y;
					job.l2w_row2[0] = vd->transform.basis.rows[2][0];
					job.l2w_row2[1] = vd->transform.basis.rows[2][1];
					job.l2w_row2[2] = vd->transform.basis.rows[2][2];
					job.l2w_row2[3] = vd->transform.origin.z;
					job.half_size_blend[0] = half_size.x;
					job.half_size_blend[1] = half_size.y;
					job.half_size_blend[2] = half_size.z;
					job.half_size_blend[3] = history_blend;
					job.slot_meta[0] = uint32_t(gi_slot);
					job.slot_meta[1] = probe_frame_counter;
					job.slot_meta[2] = 0u;
					job.slot_meta[3] = 0u;
					r_probe_jobs->push_back(job);
				}
			} else if (!vd->receive_gi && vd->rt_gi_slot >= 0) {
				_free_probe_slot(vd->rt_gi_slot);
				vd->rt_gi_slot = -1;
				vd->rt_gi_frames = 0;
				vd->rt_gi_last_frame = 0;
			} else if (!p_use_hwrt_gi && vd->rt_gi_frames > 0) {
				vd->rt_gi_frames = 0;
			}
		}
		gv.custom_params[3] = float(gi_slot);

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

	RD::get_singleton()->buffer_update(target_ssbo, 0, sizeof(LocalVolumeGPU) * count, gpu_vols);
	return count;
}

void VolumetricCloudsRD::_gather_local_lights(const RenderDataRD *p_render_data, const LocalVector<AABB> &p_vol_aabbs, const Vector3 &p_cam_pos, VolumetricCloudUBO &r_u) const {
	LightStorage *light_storage = LightStorage::get_singleton();
	uint32_t local_omni_count = 0;
	uint32_t local_spot_count = 0;
	uint32_t local_area_count = 0;

	if (light_storage != nullptr && p_vol_aabbs.size() > 0) {
		auto overlaps_volumes = [&](const Vector3 &p_pos, float p_radius) -> bool {
			Vector3 rvec(p_radius, p_radius, p_radius);
			AABB laabb(p_pos - rvec, rvec * 2.0f);
			for (uint32_t vi = 0; vi < p_vol_aabbs.size(); vi++) {
				if (p_vol_aabbs[vi].intersects(laabb)) {
					return true;
				}
			}
			return false;
		};

		auto gather_list = [&](uint32_t p_total, auto p_get_rid, bool p_add_area_ext, uint32_t *r_indices, uint32_t &r_count, uint32_t p_max) {
			float scores[16] = {};
			for (uint32_t idx = 0; idx < p_total; idx++) {
				RID li = p_get_rid(idx);
				if (!li.is_valid() || !light_storage->owns_light_instance(li)) {
					continue;
				}
				RID base = light_storage->light_instance_get_base_light(li);
				if (!base.is_valid() || light_storage->light_is_negative(base)) {
					continue;
				}
				float e = light_storage->light_get_param(base, RSE::LIGHT_PARAM_ENERGY);
				float radius = light_storage->light_get_param(base, RSE::LIGHT_PARAM_RANGE);
				if (p_add_area_ext) {
					radius += light_storage->light_area_get_size(base).length() * 0.5f;
				}
				if (e <= 0.001f || radius <= 0.05f) {
					continue;
				}
				Vector3 pos = light_storage->light_instance_get_base_transform(li).origin;
				if (!overlaps_volumes(pos, radius)) {
					continue;
				}
				float sc_val = (e * radius) / MAX(pos.distance_to(p_cam_pos), 1.0f);
				if (r_count < p_max) {
					r_indices[r_count] = idx;
					scores[r_count] = sc_val;
					r_count++;
				} else {
					uint32_t worst = 0;
					for (uint32_t k = 1; k < p_max; k++) {
						if (scores[k] < scores[worst]) {
							worst = k;
						}
					}
					if (sc_val > scores[worst]) {
						r_indices[worst] = idx;
						scores[worst] = sc_val;
					}
				}
			}
		};

		gather_list(light_storage->get_omni_light_count(), [&](uint32_t i) { return light_storage->get_omni_light_instance_rid(i); }, false, r_u.local_omni_indices, local_omni_count, 16);
		gather_list(light_storage->get_spot_light_count(), [&](uint32_t i) { return light_storage->get_spot_light_instance_rid(i); }, false, r_u.local_spot_indices, local_spot_count, 8);
		gather_list(light_storage->get_area_light_count(), [&](uint32_t i) { return light_storage->get_area_light_instance_rid(i); }, true, r_u.local_area_indices, local_area_count, 8);
	}

	r_u.local_light_counts[0] = (light_storage && light_storage->get_omni_light_buffer().is_valid()) ? local_omni_count : 0;
	r_u.local_light_counts[1] = (light_storage && light_storage->get_spot_light_buffer().is_valid()) ? local_spot_count : 0;
	r_u.local_light_counts[2] = (light_storage && light_storage->get_area_light_buffer().is_valid()) ? local_area_count : 0;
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

void VolumetricCloudsRD::_on_shadow_readback(const PackedByteArray &p_data, Ref<VolumetricCloudBuffers> p_cb, Vector2 p_center_xz, float p_inv_size, float p_cloud_floor, float p_cloud_ceiling, Vector3 p_sun_dir, uint64_t p_generation) {
	if (p_cb.is_null() || p_generation != p_cb->shadow_readback_generation) {
		return;
	}
	p_cb->shadow_readback_in_flight = false;

	const int count = VolumetricCloudBuffers::SHADOW_READBACK_SIZE * VolumetricCloudBuffers::SHADOW_READBACK_SIZE;
	if (p_data.size() < count * (int)sizeof(float)) {
		return;
	}

	MutexLock lock(p_cb->shadow_readback_mutex);
	p_cb->shadow_readback_samples.resize(count);
	memcpy(p_cb->shadow_readback_samples.ptrw(), p_data.ptr(), count * sizeof(float));
	p_cb->shadow_readback_center_xz = p_center_xz;
	p_cb->shadow_readback_inv_size = p_inv_size;
	p_cb->shadow_readback_cloud_floor = p_cloud_floor;
	p_cb->shadow_readback_cloud_ceiling = p_cloud_ceiling;
	p_cb->shadow_readback_sun_dir = p_sun_dir;
	p_cb->shadow_readback_valid = true;
}

float VolumetricCloudsRD::sample_cloud_shadow(const Ref<RenderSceneBuffersRD> &p_render_buffers, const Vector3 &p_world_pos) const {
	if (p_render_buffers.is_null() || !p_render_buffers->has_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD)) {
		return 1.0f;
	}
	Ref<VolumetricCloudBuffers> cb = p_render_buffers->get_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD);
	if (cb.is_null()) {
		return 1.0f;
	}

	MutexLock lock(cb->shadow_readback_mutex);
	if (!cb->shadow_readback_valid || cb->shadow_readback_inv_size <= 0.0f || p_world_pos.y >= cb->shadow_readback_cloud_ceiling) {
		return 1.0f;
	}
	const int res = VolumetricCloudBuffers::SHADOW_READBACK_SIZE;
	if (cb->shadow_readback_samples.size() < res * res) {
		return 1.0f;
	}

	const float dy = MAX(cb->shadow_readback_sun_dir.y, 0.12f);
	const float t_plane = (cb->shadow_readback_cloud_floor - p_world_pos.y) / dy;
	const Vector2 hit_xz(p_world_pos.x + cb->shadow_readback_sun_dir.x * t_plane, p_world_pos.z + cb->shadow_readback_sun_dir.z * t_plane);
	const Vector2 uv = (hit_xz - cb->shadow_readback_center_xz) * cb->shadow_readback_inv_size + Vector2(0.5f, 0.5f);
	if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f) {
		return 1.0f;
	}

	const float fx = CLAMP(uv.x * float(res) - 0.5f, 0.0f, float(res - 1));
	const float fy = CLAMP(uv.y * float(res) - 0.5f, 0.0f, float(res - 1));
	const int x0 = (int)Math::floor(fx);
	const int y0 = (int)Math::floor(fy);
	const int x1 = MIN(x0 + 1, res - 1);
	const int y1 = MIN(y0 + 1, res - 1);
	const float tx = fx - float(x0);
	const float ty = fy - float(y0);

	const float *data = cb->shadow_readback_samples.ptr();
	const float s00 = data[y0 * res + x0];
	const float s10 = data[y0 * res + x1];
	const float s01 = data[y1 * res + x0];
	const float s11 = data[y1 * res + x1];
	const float sx0 = Math::lerp(s00, s10, tx);
	const float sx1 = Math::lerp(s01, s11, tx);
	const float s_sky = CLAMP(Math::lerp(sx0, sx1, ty), 0.0f, 1.0f);
	const float alt_fade = Math::smoothstep(cb->shadow_readback_cloud_floor, cb->shadow_readback_cloud_ceiling, p_world_pos.y);
	return Math::lerp(s_sky, 1.0f, alt_fade);
}

VolumetricCloudsRD::CloudShadowParams VolumetricCloudsRD::get_shadow_params(const Ref<RenderSceneBuffersRD> &p_render_buffers) const {
	if (p_render_buffers.is_null() || !p_render_buffers->has_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD)) {
		return CloudShadowParams();
	}
	Ref<VolumetricCloudBuffers> cb = p_render_buffers->get_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD);
	if (cb.is_null()) {
		return CloudShadowParams();
	}
	CloudShadowParams out = cb->shadow_params;
	if (out.local_vol_shadow_count > 0) {
		RD *rd = RD::get_singleton();
		bool local_valid = rd != nullptr && out.local_vol_shadow_ssbo.is_valid() && (!out.local_vol_shape_tex.is_valid() || rd->texture_is_valid(out.local_vol_shape_tex));
		if (local_valid) {
			for (int s = 0; s < MAX_CUSTOM_MATERIAL_SLOTS; s++) {
				if (out.local_vol_custom_ad[s].is_valid() && !rd->texture_is_valid(out.local_vol_custom_ad[s])) {
					local_valid = false;
					break;
				}
			}
		}
		if (!local_valid) {
			out.clear_local_vol_shadows();
		}
	}
	bool sky_ok = out.active && out.shadow_map.is_valid();
	bool vol_ok = out.vol_active && out.vol_shadow_map.is_valid();
	bool local_vol_ok = out.local_vol_shadow_count > 0 && out.local_vol_shadow_ssbo.is_valid();
	if (!sky_ok && !vol_ok && !local_vol_ok) {
		return CloudShadowParams();
	}
	return out;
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

const VolumetricCloudsRD::CloudData &VolumetricCloudsRD::_get_standalone_cloud_data() {
	static const CloudData standalone_cd = []() {
		CloudData d;
		d.density = 0.0f;
		d.coverage = 0.0f;
		return d;
	}();
	return standalone_cd;
}

VolumetricCloudsRD::ResolvedCloudTextures VolumetricCloudsRD::_resolve_cloud_textures(const CloudData *p_cd) const {
	ResolvedCloudTextures res;
	res.weather_rd = default_weather_2d;
	res.shape_rd = default_shape_3d;
	res.detail_rd = default_detail_3d;

	TextureStorage *tex_storage = TextureStorage::get_singleton();
	ERR_FAIL_NULL_V(tex_storage, res);

	res.default_white_rd = tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	res.hp1_rd = res.default_white_rd;
	res.hp2_rd = res.default_white_rd;

	auto resolve_custom = [&](RID p_src, RID &r_dst, bool *r_flag = nullptr) {
		if (p_src.is_valid() && tex_storage->owns_texture(p_src)) {
			RID t = tex_storage->texture_get_rd_texture(p_src);
			if (t.is_valid()) {
				r_dst = t;
				if (r_flag) {
					*r_flag = true;
				}
			}
		}
	};

	resolve_custom(p_cd->weather_map, res.weather_rd);
	resolve_custom(p_cd->height_profile_1, res.hp1_rd, &res.has_hp1);
	resolve_custom(p_cd->height_profile_2, res.hp2_rd, &res.has_hp2);
	resolve_custom(p_cd->shape_noise, res.shape_rd);
	resolve_custom(p_cd->detail_noise, res.detail_rd);
	return res;
}

void VolumetricCloudsRD::_fill_cloud_common_ubo(VolumetricCloudUBO &r_u, const CloudData *p_cd, const ResolvedCloudTextures &p_tex, double p_time) const {
	Vector2 wind_dir = p_cd->wind_direction.length_squared() > 1e-6f ? p_cd->wind_direction.normalized() : Vector2(1.0f, 0.0f);
	float t_sec = float(p_time);
	float sc = MAX(p_cd->cloud_scale, 0.005f);

	r_u.time = t_sec;
	r_u.coverage = CLAMP(p_cd->coverage, 0.0f, 1.0f);

	Color amb_lin = p_cd->ambient_color.srgb_to_linear();
	r_u.ambient_color[0] = amb_lin.r;
	r_u.ambient_color[1] = amb_lin.g;
	r_u.ambient_color[2] = amb_lin.b;
	r_u.ambient_sky_affect = CLAMP(p_cd->ambient_sky_affect, 0.0f, 1.0f);

	r_u.density = MAX(p_cd->density, 0.0f);
	r_u.cloud_floor = p_cd->cloud_floor;
	r_u.cloud_ceiling = MAX(p_cd->cloud_ceiling, p_cd->cloud_floor + 50.0f);
	r_u.cloud_scale = sc;
	r_u.weather_noise_scale = MAX(p_cd->weather_noise_scale, 500.0f);
	r_u.shape_noise_scale = MAX(p_cd->shape_noise_scale, 100.0f);
	r_u.detail_noise_scale = MAX(p_cd->detail_noise_scale, 25.0f);

	r_u.vertical_noise_detail = MAX(p_cd->vertical_noise_detail, 0.05f);
	r_u.detail_erosion = CLAMP(p_cd->detail_erosion, 0.0f, 1.0f);
	r_u.detail_inversion_height = MAX(p_cd->detail_inversion_height, 0.0f);
	r_u.coverage_density_influence = CLAMP(p_cd->coverage_density_influence, 0.0f, 1.0f);

	r_u.curl_strength = MAX(p_cd->curl_strength, 0.0f);
	r_u.cloud_type_influence = CLAMP(p_cd->cloud_type_influence, 0.0f, 1.0f);
	r_u.cloud_type_scale = MAX(p_cd->cloud_type_scale, 0.02f);
	r_u.cloud_type_bias = p_cd->cloud_type_bias;
	r_u.cloud_type_contrast = MAX(p_cd->cloud_type_contrast, 0.1f);

	r_u.light_absorption = MAX(p_cd->light_absorption, 0.01f);
	r_u.powder_strength = CLAMP(p_cd->powder_strength, 0.0f, 1.0f);
	r_u.anisotropy = CLAMP(p_cd->anisotropy, 0.0f, 0.95f);
	r_u.back_anisotropy = CLAMP(p_cd->back_anisotropy, -0.9f, 0.0f);
	r_u.multi_scatter_octaves = CLAMP(p_cd->multi_scatter_octaves, 1, 4);
	r_u.aerial_perspective_distance = MAX(p_cd->aerial_perspective_distance, 100.0f);

	if (p_cd->last_wind_time < 0.0) {
		p_cd->accum_wind_x = double(wind_dir.x) * double(p_cd->wind_speed) * double(sc) * p_time;
		p_cd->accum_wind_y = double(wind_dir.y) * double(p_cd->wind_speed) * double(sc) * p_time;
		p_cd->accum_detail_wind_x = double(wind_dir.x) * double(p_cd->detail_wind_speed) * double(sc) * p_time;
		p_cd->accum_detail_wind_y = double(wind_dir.y) * double(p_cd->detail_wind_speed) * double(sc) * p_time;
		p_cd->last_wind_time = p_time;
	} else if (p_time > p_cd->last_wind_time) {
		const double dt = MIN(p_time - p_cd->last_wind_time, 0.5);
		p_cd->accum_wind_x += double(wind_dir.x) * double(p_cd->wind_speed) * double(sc) * dt;
		p_cd->accum_wind_y += double(wind_dir.y) * double(p_cd->wind_speed) * double(sc) * dt;
		p_cd->accum_detail_wind_x += double(wind_dir.x) * double(p_cd->detail_wind_speed) * double(sc) * dt;
		p_cd->accum_detail_wind_y += double(wind_dir.y) * double(p_cd->detail_wind_speed) * double(sc) * dt;
		p_cd->last_wind_time = p_time;
	} else if (p_time < p_cd->last_wind_time) {
		p_cd->last_wind_time = p_time;
	}

	r_u.wind_offset[0] = float(p_cd->accum_wind_x);
	r_u.wind_offset[1] = float(p_cd->accum_wind_y);
	r_u.detail_wind_offset[0] = float(p_cd->accum_detail_wind_x);
	r_u.detail_wind_offset[1] = float(p_cd->accum_detail_wind_y);

	r_u.earth_radius_m = 6371000.0f;
	r_u.sharpness = CLAMP(p_cd->sharpness, 0.0f, 1.0f);
	r_u.weather_map_as_mask = p_cd->weather_map_as_mask ? 1.0f : 0.0f;
	r_u.weather_map_world_size = MAX(p_cd->weather_map_world_size, 100.0f);
	r_u.ambient_occlusion_strength = CLAMP(p_cd->ambient_occlusion_strength, 0.0f, 1.0f);
	r_u.silver_lining_intensity = CLAMP(p_cd->silver_lining_intensity, 0.0f, 2.0f);
	r_u.has_height_profile_1 = p_tex.has_hp1 ? 1.0f : 0.0f;
	r_u.has_height_profile_2 = p_tex.has_hp2 ? 1.0f : 0.0f;
	r_u.exposure_scale = 1.0f;
}

void VolumetricCloudsRD::_dispatch_sky_baked(RID p_target_tex, const CloudData *p_cd, const ResolvedCloudTextures &p_tex, RID p_sky_lut_rd, RID p_trans_lut_rd, int p_wg_x, int p_wg_y) {
	if (p_wg_x <= 0 || p_wg_y <= 0) {
		return;
	}
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	RID baked_sh = sky_baked_shader.version_get_shader(sky_baked_shader_version, 0);

	RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
	RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, p_target_tex);
	RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, p_sky_lut_rd }));
	RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ p_cd->weather_map_as_mask ? linear_clamp_sampler : linear_repeat_sampler, p_tex.weather_rd }));
	RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_repeat_sampler, p_tex.shape_rd }));
	RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_repeat_sampler, p_tex.detail_rd }));
	RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ linear_clamp_sampler, p_tex.hp1_rd }));
	RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_clamp_sampler, p_tex.hp2_rd }));
	RD::Uniform u8(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 8, Vector<RID>({ linear_clamp_sampler, p_trans_lut_rd }));

	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, sky_baked_pipeline);
	rd->compute_list_bind_uniform_set(cl, usc->get_cache(baked_sh, 0, u0, u1, u2, u3, u4, u5, u6, u7, u8), 0);
	rd->compute_list_dispatch(cl, p_wg_x, p_wg_y, 1);
	rd->compute_list_end();
}

void VolumetricCloudsRD::render_shadow_map(const RenderDataRD *p_render_data, RID p_cloud_rid, double p_time) {
	if (!initialized || !p_render_data || p_render_data->render_buffers.is_null() || p_render_data->reflection_probe.is_valid()) {
		return;
	}
	Ref<RenderSceneBuffersRD> rb = p_render_data->render_buffers;
	Ref<VolumetricCloudBuffers> cb;
	if (rb->has_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD)) {
		cb = rb->get_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD);
	}

	const CloudData *cd = p_cloud_rid.is_valid() ? cloud_owner.get_or_null(p_cloud_rid) : nullptr;
	if (!cd && has_visible_local_volumes()) {
		cd = &_get_standalone_cloud_data();
	}
	bool has_sky_cloud = is_sky_cloud_active(p_cloud_rid);
	bool has_shadow_volumes = false;
	LocalVector<AABB> vol_aabbs;
	RID shadow_custom_ad[MAX_CUSTOM_MATERIAL_SLOTS];
	float vol_shadow_max_dist = MAX(GLOBAL_GET_CACHED(float, "rendering/environment/local_volume/shadow_max_distance"), 50.0f);
	int shadow_vol_count = (cd != nullptr) ? _gather_local_volumes(p_render_data, p_time, true, has_shadow_volumes, &vol_aabbs, vol_shadow_max_dist, shadow_custom_ad, nullptr) : 0;
	bool need_sky_shadows = has_sky_cloud && cd != nullptr && cd->cast_shadows && cd->shadow_strength > 0.001f;
	bool need_god_rays = has_sky_cloud && cd != nullptr && cd->god_rays_enabled && (cd->god_rays_intensity > 0.001f || cd->god_rays_shadow_darkening > 0.001f) && cd->god_rays_density > 0.001f;
	bool need_vol_shadows = cd != nullptr && has_shadow_volumes && shadow_vol_count > 0 && vol_aabbs.size() > 0;
	if (!cd || (!need_sky_shadows && !need_god_rays && !need_vol_shadows)) {
		if (cb.is_valid()) {
			cb->free_shadow_map();
			cb->free_vol_shadow_map();
			cb->shadow_params.clear_local_vol_shadows();
		}
		return;
	}

	_ensure_default_noises();
	if (cb.is_null()) {
		cb.instantiate();
		rb->set_custom_data(RB_SCOPE_VOLUMETRIC_CLOUD, cb);
	}

	ResolvedCloudTextures tex = _resolve_cloud_textures(cd);
	if (!tex.default_white_rd.is_valid()) {
		cb->shadow_params.clear_local_vol_shadows();
		return;
	}

	// Publish shadow-casting LocalVolume3D data for analytical local-light shadows (works even with no DirectionalLight3D / sun below horizon).
	if (need_vol_shadows && shadow_volume_ssbo.is_valid()) {
		AABB merged_bounds = vol_aabbs[0];
		for (uint32_t i = 1; i < vol_aabbs.size(); i++) {
			merged_bounds.merge_with(vol_aabbs[i]);
		}
		cb->shadow_params.local_vol_shadow_count = shadow_vol_count;
		cb->shadow_params.local_vol_shadow_ssbo = shadow_volume_ssbo;
		cb->shadow_params.local_vol_shape_tex = tex.shape_rd;
		for (int s = 0; s < MAX_CUSTOM_MATERIAL_SLOTS; s++) {
			cb->shadow_params.local_vol_custom_ad[s] = shadow_custom_ad[s];
		}
		cb->shadow_params.local_vol_shadow_bounds_center = merged_bounds.get_center();
		cb->shadow_params.local_vol_shadow_bounds_radius = merged_bounds.size.length() * 0.5f;
	} else {
		cb->shadow_params.clear_local_vol_shadows();
	}

	// Resolve primary scene-affecting directional light (skip SKY_ONLY and negative lights).
	DirectionalLightPick dir_picks[2];
	int dir_count = select_directional_lights(p_render_data, dir_picks, true, false, false);
	Vector3 sun_dir = (dir_count > 0) ? dir_picks[0].dir : Vector3(0.0f, 0.707f, 0.707f);
	if (dir_count == 0 || sun_dir.y <= 0.01f) {
		cb->shadow_params.active = false;
		cb->shadow_params.inv_size = 0.0f;
		cb->shadow_params.vol_active = false;
		cb->shadow_params.vol_inv_size = 0.0f;
		cb->invalidate_shadow_readback();
		return;
	}

	VolumetricCloudUBO u = {};
	_fill_cloud_common_ubo(u, cd, tex, p_time);
	u.sun_direction[0] = sun_dir.x;
	u.sun_direction[1] = sun_dir.y;
	u.sun_direction[2] = sun_dir.z;
	u.cloud_volume_count = shadow_vol_count;
	u.sky_cloud_active = has_sky_cloud ? 1.0f : 0.0f;
	u.directional_light_count = 0;

	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	bool ubo_uploaded = false;
	cb->shadow_dispatched_this_frame = false;

	float dy = MAX(sun_dir.y, 0.12f);
	cb->shadow_params.light_dir = sun_dir;

	// Pass A: Pure 2D high-altitude sky cloud shadow map (R16F).
	// Time-gated full refresh (monotonic wall-clock cadence scaled by texel wind drift) avoids redundant
	// 240Hz 512x512 dispatches while guaranteeing zero in-place checkerboard shear and immediate response
	// on init, camera texel snap, sun jump, or parameter changes.
	if (need_sky_shadows || need_god_rays) {
		int shadow_size = CLAMP(cd->shadow_map_size, 128, 2048);
		cb->ensure_shadow_map(shadow_size);

		float radius = MAX(cd->shadow_coverage_radius, 50.0f);
		float texel_m = (2.0f * radius) / float(shadow_size);
		Vector3 cam_pos = p_render_data->scene_data->cam_transform.origin;
		float t_cam_plane = (u.cloud_floor - cam_pos.y) / dy;
		Vector2 raw_center(cam_pos.x + sun_dir.x * t_cam_plane, cam_pos.z + sun_dir.z * t_cam_plane);
		Vector2 center_xz(Math::floor(raw_center.x / texel_m) * texel_m, Math::floor(raw_center.y / texel_m) * texel_m);
		float eff_strength = need_sky_shadows ? CLAMP(cd->shadow_strength, 0.0f, 1.0f) : 1.0f;

		const double wall_time = double(OS::get_singleton()->get_ticks_usec()) * 1e-6;
		bool sim_time_rewound = cb->shadow_map_valid && (p_time < cb->shadow_last_sim_time);
		float sun_delta = cb->shadow_map_valid ? (1.0f - cb->shadow_last_sun_dir.dot(sun_dir)) : 1.0f;
		bool need_immediate_shadow = !cb->shadow_map_valid ||
				sim_time_rewound ||
				cb->shadow_last_cloud_rid != p_cloud_rid ||
				cb->shadow_last_cloud_version != cd->version ||
				!cb->shadow_last_center_xz.is_equal_approx(center_xz) ||
				Math::abs(cb->shadow_last_radius - radius) > 0.5f ||
				Math::abs(cb->shadow_last_strength - eff_strength) > 1e-3f ||
				sun_delta > 1e-4f;

		bool sun_moving = sun_delta > 1e-6f;
		bool wind_moving = cd->wind_speed > 0.01f && Math::abs(p_time - cb->shadow_last_sim_time) > 1e-6;
		double refresh_interval = sun_moving ? 0.033 : CLAMP(double(texel_m) / MAX(double(cd->wind_speed) * 8.0, 0.01), 0.033, 0.080);
		bool need_periodic_shadow = !need_immediate_shadow && (wind_moving || sun_moving) && ((wall_time - cb->shadow_last_update_wall_time) >= refresh_interval);

		bool shadow_updated = false;
		if (need_immediate_shadow || need_periodic_shadow) {
			if (!ubo_uploaded) {
				rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &u);
				ubo_uploaded = true;
			}

			struct ShadowPushConstant {
				float center_xz[2];
				float radius;
				float strength;
				int32_t shadow_size;
				float pad[3];
			} sp = {
				{ center_xz.x, center_xz.y },
				radius,
				eff_strength,
				shadow_size,
				{ 0.0f, 0.0f, 0.0f }
			};

			rd->draw_command_begin_label("VolumetricCloud: Sky 2D Shadow Map");
			RID sh = shadow_shader.version_get_shader(shadow_shader_version, 0);
			RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
			RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, cb->shadow_map);
			RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ cd->weather_map_as_mask ? linear_clamp_sampler : linear_repeat_sampler, tex.weather_rd }));
			RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_repeat_sampler, tex.shape_rd }));
			RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp_sampler, tex.hp1_rd }));
			RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_clamp_sampler, tex.hp2_rd }));

			RD::ComputeListID cl = rd->compute_list_begin();
			rd->compute_list_bind_compute_pipeline(cl, shadow_pipelines[0]);
			rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u0, u1, u2, u3, u4, u5), 0);
			rd->compute_list_set_push_constant(cl, &sp, sizeof(sp));
			rd->compute_list_dispatch(cl, (shadow_size + 7) / 8, (shadow_size + 7) / 8, 1);
			rd->compute_list_end();
			rd->draw_command_end_label();

			cb->shadow_map_valid = true;
			cb->shadow_dispatched_this_frame = true;
			cb->shadow_last_update_wall_time = wall_time;
			cb->shadow_last_sim_time = p_time;
			cb->shadow_last_sun_dir = sun_dir;
			cb->shadow_last_center_xz = center_xz;
			cb->shadow_last_radius = radius;
			cb->shadow_last_strength = eff_strength;
			cb->shadow_last_cloud_rid = p_cloud_rid;
			cb->shadow_last_cloud_version = cd->version;
			shadow_updated = true;
		}

		cb->shadow_params.active = need_sky_shadows;
		cb->shadow_params.shadow_map = cb->shadow_map;
		cb->shadow_params.center_xz = center_xz;
		cb->shadow_params.inv_size = 1.0f / (2.0f * radius);
		cb->shadow_params.cloud_floor = u.cloud_floor;
		cb->shadow_params.cloud_ceiling = u.cloud_ceiling;
		cb->shadow_params.pcf_filter = cd->shadow_pcf_filter;

		// Downsample 2D sky cloud shadow map to 32x32 and schedule non-blocking async CPU readback
		// only when sky shadows are actually enabled, shadow data updated (or not yet read back), and no previous readback is in flight.
		if (need_sky_shadows) {
			if ((shadow_updated || !cb->shadow_readback_valid) && !cb->shadow_readback_in_flight && cb->shadow_readback_buf.is_valid()) {
				const int rb_size = VolumetricCloudBuffers::SHADOW_READBACK_SIZE;
				struct ReadbackPushConstant {
					int32_t out_size;
					float inv_out_size;
					float pad0;
					float pad1;
				} rp = { rb_size, 1.0f / float(rb_size), 0.0f, 0.0f };

				RID rb_sh = shadow_shader.version_get_shader(shadow_shader_version, 2);
				RD::Uniform ru0(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ linear_clamp_sampler, cb->shadow_map }));
				RD::Uniform ru1(RD::UNIFORM_TYPE_STORAGE_BUFFER, 1, cb->shadow_readback_buf);

				RD::ComputeListID rb_cl = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(rb_cl, shadow_pipelines[2]);
				rd->compute_list_bind_uniform_set(rb_cl, usc->get_cache(rb_sh, 0, ru0, ru1), 0);
				rd->compute_list_set_push_constant(rb_cl, &rp, sizeof(rp));
				rd->compute_list_dispatch(rb_cl, (rb_size + 7) / 8, (rb_size + 7) / 8, 1);
				rd->compute_list_end();

				Callable cb_fn = callable_mp_static(&VolumetricCloudsRD::_on_shadow_readback).bind(cb, center_xz, cb->shadow_params.inv_size, u.cloud_floor, u.cloud_ceiling, sun_dir, cb->shadow_readback_generation);
				if (rd->buffer_get_data_async(cb->shadow_readback_buf, cb_fn) == OK) {
					cb->shadow_readback_in_flight = true;
				}
			}
		} else {
			cb->invalidate_shadow_readback();
		}
	} else {
		cb->free_shadow_map();
	}

	// Pass B: Dedicated 3D height-sliced shadow volume (R16F) for LocalVolume3D nodes.
	if (need_vol_shadows) {
		if (!ubo_uploaded) {
			rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &u);
			ubo_uploaded = true;
		}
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
		RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_repeat_sampler, tex.shape_rd }));
		RD::Uniform u3(RD::UNIFORM_TYPE_STORAGE_BUFFER, 3, shadow_volume_ssbo);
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
		cb->free_vol_shadow_map();
	}
}

void VolumetricCloudsRD::free_reflection_cache(RID p_sky_rid) {
	ReflectionCacheEntry *entry = refl_caches.getptr(p_sky_rid);
	if (entry) {
		entry->octmap.free_textures();
		refl_caches.erase(p_sky_rid);
	}
}

bool VolumetricCloudsRD::update_reflection_cache(
		RID p_sky_rid,
		RID p_cloud_rid,
		const RenderDataRD *p_render_data,
		const Vector3 &p_cam_pos,
		double p_time) {
	if (!p_sky_rid.is_valid()) {
		return false;
	}
	const CloudData *cd = is_sky_cloud_active(p_cloud_rid) ? cloud_owner.get_or_null(p_cloud_rid) : nullptr;
	if (!cd || !cd->sky_ibl_enabled || (cd->sky_reflection_affect <= 0.0005f && cd->sky_ambient_affect <= 0.0005f)) {
		ReflectionCacheEntry *existing = refl_caches.getptr(p_sky_rid);
		if (existing) {
			existing->octmap.free_textures();
			refl_caches.erase(p_sky_rid);
			return true;
		}
		return false;
	}

	_ensure_default_noises();
	ReflectionCacheEntry &rc = refl_caches[p_sky_rid];
	rc.octmap.ensure(REFL_OCTMAP_SIZE);

	// Select un-exposure-normalized sky-visible directional lights (exposure_scale is applied once in composite_to_sky_octmap).
	DirectionalLightPick picks[2];
	int dir_count = select_directional_lights(p_render_data, picks, false, true, false);
	Vector3 p_dir = (dir_count > 0) ? picks[0].dir : Vector3(0.0f, 0.707f, 0.707f);
	Color p_col = (dir_count > 0) ? picks[0].color : Color(0.0f, 0.0f, 0.0f);
	float p_energy = (dir_count > 0) ? picks[0].energy : 0.0f;
	Vector3 s_dir = (dir_count > 1) ? picks[1].dir : Vector3(0.0f, -1.0f, 0.0f);
	Color s_col = (dir_count > 1) ? picks[1].color : Color(0.0f, 0.0f, 0.0f);
	float s_energy = (dir_count > 1) ? picks[1].energy : 0.0f;

	TextureStorage *tex_storage = TextureStorage::get_singleton();
	ERR_FAIL_NULL_V(tex_storage, false);
	ResolvedCloudTextures tex = _resolve_cloud_textures(cd);

	AtmosphereRD *atmos = AtmosphereRD::get_singleton();
	bool use_sky_lut = atmos != nullptr && atmos->is_active() && atmos->get_sky_view_lut_rd().is_valid();
	RID sky_lut_rd = use_sky_lut ? atmos->get_sky_view_lut_rd() : tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	bool use_transmittance_lut = atmos != nullptr && atmos->is_active() && atmos->get_transmittance_lut_rd().is_valid();
	RID trans_lut_rd = use_transmittance_lut ? atmos->get_transmittance_lut_rd() : tex.default_white_rd;

	bool light_changed = (1.0f - rc.last_sun_dir.dot(p_dir)) > 1e-4f ||
			Math::abs(rc.last_primary_energy - p_energy) > 1e-3f ||
			!rc.last_primary_color.is_equal_approx(p_col) ||
			(1.0f - rc.last_secondary_dir.dot(s_dir)) > 1e-4f ||
			Math::abs(rc.last_secondary_energy - s_energy) > 1e-3f ||
			!rc.last_secondary_color.is_equal_approx(s_col);
	if (rc.last_cloud_rid != p_cloud_rid || rc.last_cloud_version != cd->version || light_changed) {
		rc.octmap.needs_full_init = true;
		rc.last_cloud_rid = p_cloud_rid;
		rc.last_cloud_version = cd->version;
		rc.last_sun_dir = p_dir;
		rc.last_primary_color = p_col;
		rc.last_primary_energy = p_energy;
		rc.last_secondary_dir = s_dir;
		rc.last_secondary_color = s_col;
		rc.last_secondary_energy = s_energy;
		rc.octmap.tile_idx = 0;
	}

	const double wall_time = double(OS::get_singleton()->get_ticks_usec()) * 1e-6;
	bool cloud_moving = cd->wind_speed > 0.01f;
	float cam_frame_move_sq = (p_cam_pos - rc.last_cam_pos).length_squared();
	bool cam_fast_moving = cam_frame_move_sq > 0.25f;
	bool cam_moved_far = (p_cam_pos - rc.cycle_cam_pos).length_squared() > 100.0f;
	rc.last_cam_pos = p_cam_pos;
	if (!rc.octmap.needs_full_init && !cloud_moving && !cam_moved_far && rc.octmap.tile_idx == 0) {
		if (rc.octmap.blend < 1.0f) {
			rc.octmap.blend = MIN(rc.octmap.blend + 0.5f, 1.0f);
			rc.last_sky_dirty_wall_time = wall_time;
			return true;
		}
		return false;
	}

	// Wall-clock time-based update cadence (frame-rate independent & pause-safe): keeps IBL cost
	// negligible at 240+ FPS while remaining smooth and responsive during wind drift or fast camera flight.
	constexpr int GRID_DIM = 4;
	constexpr int TOTAL_TILES = GRID_DIM * GRID_DIM;
	constexpr int REFL_BLOCKS = (REFL_OCTMAP_SIZE + 7) / 8;
	double tile_interval = cam_fast_moving ? 0.012 : 0.025;
	double dirty_interval = cam_fast_moving ? 0.066 : 0.125;

	if (!rc.octmap.needs_full_init && (wall_time - rc.last_tile_wall_time) < tile_interval) {
		return false;
	}

	// Always advance cloud wind with live p_time (never rewind cd->last_wind_time with a backdated cycle_time!),
	// then snapshot and restore frozen per-cycle wind/camera/light state so all 16 strided tiles belong to
	// the exact same instant in time with zero 8x8 block boundary shear.
	VolumetricCloudUBO u = {};
	_fill_cloud_common_ubo(u, cd, tex, p_time);
	if (rc.octmap.needs_full_init || rc.octmap.tile_idx == 0) {
		rc.cycle_cam_pos = p_cam_pos;
		rc.cycle_time = p_time;
		rc.cycle_wind_offset[0] = u.wind_offset[0];
		rc.cycle_wind_offset[1] = u.wind_offset[1];
		rc.cycle_detail_wind_offset[0] = u.detail_wind_offset[0];
		rc.cycle_detail_wind_offset[1] = u.detail_wind_offset[1];
		rc.cycle_sun_dir = p_dir;
		rc.cycle_primary_color = p_col;
		rc.cycle_primary_energy = p_energy;
		rc.cycle_secondary_dir = s_dir;
		rc.cycle_secondary_color = s_col;
		rc.cycle_secondary_energy = s_energy;
	}
	u.time = float(rc.cycle_time);
	u.wind_offset[0] = rc.cycle_wind_offset[0];
	u.wind_offset[1] = rc.cycle_wind_offset[1];
	u.detail_wind_offset[0] = rc.cycle_detail_wind_offset[0];
	u.detail_wind_offset[1] = rc.cycle_detail_wind_offset[1];
	u.cam_pos[0] = rc.cycle_cam_pos.x;
	u.cam_pos[1] = rc.cycle_cam_pos.y;
	u.cam_pos[2] = rc.cycle_cam_pos.z;

	u.sun_direction[0] = rc.cycle_sun_dir.x;
	u.sun_direction[1] = rc.cycle_sun_dir.y;
	u.sun_direction[2] = rc.cycle_sun_dir.z;
	u.sun_energy = rc.cycle_primary_energy;
	u.sun_color[0] = rc.cycle_primary_color.r;
	u.sun_color[1] = rc.cycle_primary_color.g;
	u.sun_color[2] = rc.cycle_primary_color.b;

	const float detail_comp = CLAMP(cd->detail_erosion, 0.0f, 1.0f);
	u.coverage = CLAMP(cd->coverage - detail_comp * 0.16f, 0.0f, 1.0f);
	u.density = MAX(cd->density * (1.0f - detail_comp * 0.15f), 0.0f);
	u.detail_erosion = 0.0f;
	u.curl_strength = 0.0f;
	u.sharpness *= 0.35f;

	u.max_steps = 24;
	u.light_steps = 4;
	u.sky_lut_active = use_sky_lut ? 1.0f : 0.0f;

	u.secondary_light_dir[0] = rc.cycle_secondary_dir.x;
	u.secondary_light_dir[1] = rc.cycle_secondary_dir.y;
	u.secondary_light_dir[2] = rc.cycle_secondary_dir.z;
	u.secondary_light_energy = rc.cycle_secondary_energy;
	u.secondary_light_color[0] = rc.cycle_secondary_color.r;
	u.secondary_light_color[1] = rc.cycle_secondary_color.g;
	u.secondary_light_color[2] = rc.cycle_secondary_color.b;

	u.atmos_earth_radius_km = (atmos != nullptr) ? atmos->get_parameters().earth_radius_km : 6371.0f;
	u.atmos_thickness_km = (atmos != nullptr) ? atmos->get_parameters().atmosphere_thickness_km : 100.0f;
	u.transmittance_lut_active = use_transmittance_lut ? 1.0f : 0.0f;
	u.sky_baked_size[0] = REFL_OCTMAP_SIZE;
	u.sky_baked_size[1] = REFL_OCTMAP_SIZE;

	bool should_dirty_sky = false;
	RD *rd = RD::get_singleton();

	rd->draw_command_begin_label("VolumetricCloud: Update Triple-Buffered Reflection Cache");
	if (rc.octmap.needs_full_init) {
		u.tile_offset[0] = 0;
		u.tile_offset[1] = 0;
		u.tile_size[0] = REFL_OCTMAP_SIZE;
		u.tile_size[1] = REFL_OCTMAP_SIZE;
		u.sky_baked_tile_stride[0] = 1;
		u.sky_baked_tile_stride[1] = 1;
		rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &u);

		_dispatch_sky_baked(rc.octmap.tex[0], cd, tex, sky_lut_rd, trans_lut_rd, REFL_BLOCKS, REFL_BLOCKS);
		rd->texture_copy(rc.octmap.tex[0], rc.octmap.tex[1], Vector3(0, 0, 0), Vector3(0, 0, 0), Vector3(REFL_OCTMAP_SIZE, REFL_OCTMAP_SIZE, 1), 0, 0, 0, 0);
		rd->texture_copy(rc.octmap.tex[0], rc.octmap.tex[2], Vector3(0, 0, 0), Vector3(0, 0, 0), Vector3(REFL_OCTMAP_SIZE, REFL_OCTMAP_SIZE, 1), 0, 0, 0, 0);
		rc.octmap.needs_full_init = false;
		rc.octmap.tile_idx = 0;
		rc.octmap.blend = 1.0f;
		rc.last_tile_wall_time = wall_time;
		rc.last_sky_dirty_wall_time = wall_time;
		should_dirty_sky = true;
	} else {
		int tx = rc.octmap.tile_idx % GRID_DIM;
		int ty = rc.octmap.tile_idx / GRID_DIM;
		int wg_x = (tx < REFL_BLOCKS) ? ((REFL_BLOCKS - 1 - tx) / GRID_DIM + 1) : 0;
		int wg_y = (ty < REFL_BLOCKS) ? ((REFL_BLOCKS - 1 - ty) / GRID_DIM + 1) : 0;
		u.tile_offset[0] = tx;
		u.tile_offset[1] = ty;
		u.tile_size[0] = wg_x * 8;
		u.tile_size[1] = wg_y * 8;
		u.sky_baked_tile_stride[0] = GRID_DIM;
		u.sky_baked_tile_stride[1] = GRID_DIM;
		rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &u);

		_dispatch_sky_baked(rc.octmap.tex[rc.octmap.write_slot], cd, tex, sky_lut_rd, trans_lut_rd, wg_x, wg_y);

		rc.last_tile_wall_time = wall_time;
		rc.octmap.tile_idx++;
		rc.octmap.blend = float(rc.octmap.tile_idx) / float(TOTAL_TILES);
		if (rc.octmap.tile_idx >= TOTAL_TILES) {
			rc.octmap.tile_idx = 0;
			rc.octmap.rotate_slots();
			rc.octmap.blend = 0.0f;
		}

		if ((wall_time - rc.last_sky_dirty_wall_time) >= dirty_interval) {
			rc.last_sky_dirty_wall_time = wall_time;
			should_dirty_sky = true;
		}
	}
	rd->draw_command_end_label();

	return should_dirty_sky;
}

void VolumetricCloudsRD::composite_to_sky_octmap(
		RID p_sky_rid,
		RID p_octmap_view,
		const Size2i &p_octmap_size,
		float p_border_size_y,
		float p_exposure_scale,
		const Basis &p_sky_orientation,
		RID p_cloud_rid,
		float p_cloud_affect,
		float p_hdr_limit_ratio) {
	const ReflectionCacheEntry *rc = refl_caches.getptr(p_sky_rid);
	if (!rc || !rc->octmap.is_valid() || !is_sky_ibl_active(p_cloud_rid) || p_cloud_affect <= 0.0005f || !p_octmap_view.is_valid() || p_octmap_size.x <= 0 || p_octmap_size.y <= 0) {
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
		float sky_orient_row0[4];
		float sky_orient_row1[4];
		float sky_orient_row2[4];
	} so = {
		{ p_octmap_size.x, p_octmap_size.y },
		p_border_size_y,
		p_exposure_scale,
		CLAMP(rc->octmap.blend, 0.0f, 1.0f),
		CLAMP(p_cloud_affect, 0.0f, 1.0f),
		MAX(p_hdr_limit_ratio, 0.0f),
		0.0f,
		{ p_sky_orientation.rows[0][0], p_sky_orientation.rows[0][1], p_sky_orientation.rows[0][2], 0.0f },
		{ p_sky_orientation.rows[1][0], p_sky_orientation.rows[1][1], p_sky_orientation.rows[1][2], 0.0f },
		{ p_sky_orientation.rows[2][0], p_sky_orientation.rows[2][1], p_sky_orientation.rows[2][2], 0.0f },
	};

	rd->draw_command_begin_label("VolumetricCloud: Composite Reflection Cache to Sky Octmap");
	RID sh = sky_octmap_shader.version_get_shader(sky_octmap_shader_version, 0);
	RD::Uniform u0(RD::UNIFORM_TYPE_IMAGE, 0, p_octmap_view);
	RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ linear_clamp_sampler, rc->octmap.tex[rc->octmap.from_slot] }));
	RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, rc->octmap.tex[rc->octmap.to_slot] }));

	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, sky_octmap_pipeline);
	rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u0, u1, u2), 0);
	rd->compute_list_set_push_constant(cl, &so, sizeof(so));
	rd->compute_list_dispatch(cl, (p_octmap_size.x + 7) / 8, (p_octmap_size.y + 7) / 8, 1);
	rd->compute_list_end();
	rd->draw_command_end_label();
}

void VolumetricCloudsRD::_render_sky_baked(
		Ref<VolumetricCloudBuffers> &p_cb,
		const CloudData *p_cd,
		const ResolvedCloudTextures &p_tex,
		RID p_cloud_rid,
		RID p_sky_rid,
		const Vector3 &p_sun_dir,
		RID p_full_color,
		RID p_full_depth,
		const Size2i &p_full_size,
		RID p_sky_lut_rd,
		RID p_trans_lut_rd,
		RID p_vfog_rd,
		RID p_cloud_shadow_rd,
		VolumetricCloudUBO &r_u) {
	int baked_res = CLAMP(p_cd->sky_baked_resolution, 256, 2048);
	p_cb->sky_baked.ensure(baked_res);

	const double wall_time = double(OS::get_singleton()->get_ticks_usec()) * 1e-6;
	const double frame_dt = (p_cb->sky_baked_last_frame_wall_time > 0.0) ? (wall_time - p_cb->sky_baked_last_frame_wall_time) : 0.016;
	p_cb->sky_baked_last_frame_wall_time = wall_time;

	bool was_already_primed = !p_cb->sky_baked.needs_full_init && p_cb->last_render_mode == 0;
	bool resource_changed = (p_cb->last_cloud_rid != p_cloud_rid);
	// Measure single-frame sun angular delta (prev_sun_dir is updated every frame) so smooth timelapse
	// transitions never trigger a hard 3-slot reset; only true teleports (> ~16 deg in one frame) do.
	const float sun_frame_delta = was_already_primed ? (1.0f - p_cb->last_sun_dir.dot(p_sun_dir)) : 0.0f;
	bool sun_teleported = was_already_primed && (sun_frame_delta > 0.04f);
	bool params_changed = (p_cb->last_cloud_version != p_cd->version);
	p_cb->last_sun_dir = p_sun_dir;

	int target_tpf = 1;
	if (!sun_teleported && sun_frame_delta > 1.2e-4f) {
		target_tpf = 4;
		p_cb->sky_baked_fast_sun_frames = 16;
	} else if (!sun_teleported && sun_frame_delta > 1.5e-5f) {
		target_tpf = 2;
		p_cb->sky_baked_fast_sun_frames = 16;
	} else if (p_cb->sky_baked_fast_sun_frames > 0) {
		p_cb->sky_baked_fast_sun_frames--;
		target_tpf = p_cb->sky_baked_tiles_per_frame;
	}

	if (!was_already_primed || resource_changed || sun_teleported) {
		p_cb->sky_baked.needs_full_init = true;
		p_cb->sky_baked_fast_preview = false;
		p_cb->sky_baked_refine_fast = false;
		p_cb->sky_baked_tiles_per_frame = 1;
		p_cb->sky_baked_cycle_grid_dim = 0;
		p_cb->last_cloud_version = p_cd->version;
	} else if (params_changed) {
		p_cb->sky_baked.needs_full_init = true;
		p_cb->sky_baked_fast_preview = true;
		p_cb->sky_baked_refine_fast = true;
		p_cb->sky_baked_tiles_per_frame = 1;
		p_cb->sky_baked_cycle_grid_dim = 0;
		p_cb->last_cloud_version = p_cd->version;
	}

	int update_frames = CLAMP(p_cd->sky_baked_update_frames, 1, 64);
	// Keep tile grid latched per cycle so changing sky_baked_update_frames mid-cycle never mixes strides
	// or promotes a partially written octmap slot.
	int desired_grid_dim = p_cb->sky_baked_refine_fast ? 4 : ((update_frames >= 64) ? 8 : ((update_frames >= 16) ? 4 : 1));
	if (p_cb->sky_baked.needs_full_init || p_cb->sky_baked.tile_idx == 0 || p_cb->sky_baked_cycle_grid_dim <= 0) {
		p_cb->sky_baked_cycle_grid_dim = desired_grid_dim;
	}
	int grid_dim = p_cb->sky_baked_cycle_grid_dim;
	int total_tiles = grid_dim * grid_dim;
	int baked_blocks = (baked_res + 7) / 8;

	if (total_tiles <= 1) {
		p_cb->sky_baked_tiles_per_frame = 1;
	} else {
		int cur_tpf = CLAMP(p_cb->sky_baked_tiles_per_frame, 1, 4);
		int desired_tpf = MIN(target_tpf, total_tiles);
		if (desired_tpf > cur_tpf) {
			cur_tpf = MIN(cur_tpf * 2, desired_tpf);
		} else if (desired_tpf < cur_tpf) {
			cur_tpf = MAX(cur_tpf / 2, desired_tpf);
		}
		p_cb->sky_baked_tiles_per_frame = cur_tpf;
	}

	const bool god_rays_active = p_cd->god_rays_enabled && (p_cd->god_rays_intensity > 0.001f || p_cd->god_rays_shadow_darkening > 0.001f) && p_cd->god_rays_density > 0.001f && r_u.shadow_map_bounds[2] > 0.0f;
	Size2i gr_size;
	if (god_rays_active) {
		gr_size = Size2i((p_full_size.x + 1) / 2, (p_full_size.y + 1) / 2);
		p_cb->ensure_sky_baked_god_rays_buffers(gr_size);
		r_u.god_rays_size[0] = gr_size.x;
		r_u.god_rays_size[1] = gr_size.y;
	} else {
		p_cb->free_sky_baked_god_rays_buffers();
		r_u.god_rays_size[0] = 0;
		r_u.god_rays_size[1] = 0;
	}
	r_u.sky_baked_size[0] = baked_res;
	r_u.sky_baked_size[1] = baked_res;

	const int baked_hi_steps = CLAMP(p_cd->max_steps * 3, 160, 224);
	RD *rd = RD::get_singleton();

	// Freeze snapshot state at the start of every Sky-Baked write_slot cycle so all strided 8x8 blocks
	// in write_slot correspond to the exact same instant in time (eliminating block boundary shear seams).
	if (p_cb->sky_baked.needs_full_init || p_cb->sky_baked.tile_idx == 0) {
		for (int i = 0; i < 3; i++) {
			p_cb->sky_baked_cycle_cam_pos[i] = r_u.cam_pos[i];
			p_cb->sky_baked_cycle_sun_dir[i] = r_u.sun_direction[i];
			p_cb->sky_baked_cycle_sun_color[i] = r_u.sun_color[i];
			p_cb->sky_baked_cycle_sec_dir[i] = r_u.secondary_light_dir[i];
			p_cb->sky_baked_cycle_sec_color[i] = r_u.secondary_light_color[i];
			p_cb->sky_baked_cycle_ambient_color[i] = r_u.ambient_color[i];
		}
		p_cb->sky_baked_cycle_wind_offset[0] = r_u.wind_offset[0];
		p_cb->sky_baked_cycle_wind_offset[1] = r_u.wind_offset[1];
		p_cb->sky_baked_cycle_detail_wind_offset[0] = r_u.detail_wind_offset[0];
		p_cb->sky_baked_cycle_detail_wind_offset[1] = r_u.detail_wind_offset[1];
		p_cb->sky_baked_cycle_time = r_u.time;
		p_cb->sky_baked_cycle_sun_energy = r_u.sun_energy;
		p_cb->sky_baked_cycle_sec_energy = r_u.secondary_light_energy;
	}

	auto make_bake_ubo = [&]() -> VolumetricCloudUBO {
		VolumetricCloudUBO bu = r_u;
		for (int i = 0; i < 3; i++) {
			bu.cam_pos[i] = p_cb->sky_baked_cycle_cam_pos[i];
			bu.sun_direction[i] = p_cb->sky_baked_cycle_sun_dir[i];
			bu.sun_color[i] = p_cb->sky_baked_cycle_sun_color[i];
			bu.secondary_light_dir[i] = p_cb->sky_baked_cycle_sec_dir[i];
			bu.secondary_light_color[i] = p_cb->sky_baked_cycle_sec_color[i];
			bu.ambient_color[i] = p_cb->sky_baked_cycle_ambient_color[i];
		}
		bu.wind_offset[0] = p_cb->sky_baked_cycle_wind_offset[0];
		bu.wind_offset[1] = p_cb->sky_baked_cycle_wind_offset[1];
		bu.detail_wind_offset[0] = p_cb->sky_baked_cycle_detail_wind_offset[0];
		bu.detail_wind_offset[1] = p_cb->sky_baked_cycle_detail_wind_offset[1];
		bu.time = p_cb->sky_baked_cycle_time;
		bu.sun_energy = p_cb->sky_baked_cycle_sun_energy;
		bu.secondary_light_energy = p_cb->sky_baked_cycle_sec_energy;
		return bu;
	};

	bool rotate_after_composite = false;
	if (p_cb->sky_baked.needs_full_init) {
		VolumetricCloudUBO bake_u = make_bake_ubo();
		bake_u.max_steps = p_cb->sky_baked_fast_preview ? CLAMP(p_cd->max_steps, 48, 96) : baked_hi_steps;
		bake_u.tile_offset[0] = 0;
		bake_u.tile_offset[1] = 0;
		bake_u.tile_size[0] = baked_res;
		bake_u.tile_size[1] = baked_res;
		bake_u.sky_baked_tile_stride[0] = 1;
		bake_u.sky_baked_tile_stride[1] = 1;
		bake_u.sky_baked_blend = 1.0f;
		rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &bake_u);

		_dispatch_sky_baked(p_cb->sky_baked.tex[0], p_cd, p_tex, p_sky_lut_rd, p_trans_lut_rd, baked_blocks, baked_blocks);
		rd->texture_copy(p_cb->sky_baked.tex[0], p_cb->sky_baked.tex[1], Vector3(0, 0, 0), Vector3(0, 0, 0), Vector3(baked_res, baked_res, 1), 0, 0, 0, 0);
		rd->texture_copy(p_cb->sky_baked.tex[0], p_cb->sky_baked.tex[2], Vector3(0, 0, 0), Vector3(0, 0, 0), Vector3(baked_res, baked_res, 1), 0, 0, 0, 0);
		p_cb->sky_baked.needs_full_init = false;
		p_cb->sky_baked_fast_preview = false;
		p_cb->sky_baked.tile_idx = 0;
		p_cb->sky_baked_last_tile_wall_time = wall_time;
		r_u.sky_baked_blend = 1.0f;
	} else {
		// Monotonic wall-clock multi-tile cadence (~60 tiles/sec in steady state) so 240+ FPS displays
		// don't bake the sky 4x more often than 60 FPS while sky_baked_blend still interpolates smoothly
		// every frame. Bypass throttling during slider refinement, sun timelapse, or 1-frame full updates.
		const double tile_interval = 1.0 / 60.0;
		const bool allow_throttle = (total_tiles > 1) && !p_cb->sky_baked_refine_fast && (p_cb->sky_baked_tiles_per_frame <= 1);
		const double elapsed_since_tile = wall_time - p_cb->sky_baked_last_tile_wall_time;
		// Only stagger away from shadow/IBL frames in high-FPS regime (> ~90 FPS) so 30-60 FPS never starves.
		const bool high_fps_stagger = (frame_dt > 0.0 && frame_dt < 0.011);
		const ReflectionCacheEntry *rc = p_sky_rid.is_valid() ? refl_caches.getptr(p_sky_rid) : nullptr;
		const bool ibl_dirty_recent = (rc != nullptr) && ((wall_time - rc->last_sky_dirty_wall_time) < 0.002);
		const bool collided_heavy = allow_throttle && high_fps_stagger && (p_cb->shadow_dispatched_this_frame || ibl_dirty_recent) && (elapsed_since_tile < tile_interval * 2.5);
		const bool dispatch_tiles = (!allow_throttle || (elapsed_since_tile >= tile_interval)) && !collided_heavy;

		if (dispatch_tiles) {
			const int tiles_this_frame = MIN(p_cb->sky_baked_tiles_per_frame, total_tiles - p_cb->sky_baked.tile_idx);
			const int end_tile_idx = p_cb->sky_baked.tile_idx + tiles_this_frame;
			// Advance cross-fade monotonically up to 1.0 BEFORE rotating slots, preventing end-of-cycle pop-back.
			r_u.sky_baked_blend = float(end_tile_idx) / float(total_tiles);

			VolumetricCloudUBO bake_u = make_bake_ubo();
			bake_u.max_steps = baked_hi_steps;
			bake_u.sky_baked_tile_stride[0] = grid_dim;
			bake_u.sky_baked_tile_stride[1] = grid_dim;
			bake_u.sky_baked_blend = r_u.sky_baked_blend;

			for (int k = 0; k < tiles_this_frame; k++) {
				int cur_idx = p_cb->sky_baked.tile_idx + k;
				int tx = cur_idx % grid_dim;
				int ty = cur_idx / grid_dim;
				int wg_x = (tx < baked_blocks) ? ((baked_blocks - 1 - tx) / grid_dim + 1) : 0;
				int wg_y = (ty < baked_blocks) ? ((baked_blocks - 1 - ty) / grid_dim + 1) : 0;
				bake_u.tile_offset[0] = tx;
				bake_u.tile_offset[1] = ty;
				bake_u.tile_size[0] = wg_x * 8;
				bake_u.tile_size[1] = wg_y * 8;
				rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &bake_u);
				_dispatch_sky_baked(p_cb->sky_baked.tex[p_cb->sky_baked.write_slot], p_cd, p_tex, p_sky_lut_rd, p_trans_lut_rd, wg_x, wg_y);
			}

			p_cb->sky_baked_last_tile_wall_time = wall_time;
			p_cb->sky_baked.tile_idx = end_tile_idx;
			if (p_cb->sky_baked.tile_idx >= total_tiles) {
				p_cb->sky_baked.tile_idx = 0;
				if (total_tiles == 1) {
					// 1x1 full-frame update: rotate immediately so composite displays the freshly baked frame at blend=1.0.
					p_cb->sky_baked.rotate_slots();
				} else {
					// Multi-tile cycle: composite reaches to_slot at blend=1.0 first, then rotate so next cycle starts seamlessly from it.
					rotate_after_composite = true;
				}
			}
		} else {
			double frac_in_tile = CLAMP(elapsed_since_tile / tile_interval, 0.0, 1.0);
			r_u.sky_baked_blend = CLAMP((float(p_cb->sky_baked.tile_idx) + float(frac_in_tile)) / float(total_tiles), 0.0f, 1.0f);
		}
	}

	// Always upload live per-frame UBO (live cam_pos, sun_direction, inv_projection, god_rays_size, sky_baked_blend)
	// before running God Rays and Composite.
	rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &r_u);

	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();

	// Half-resolution Sky-Baked God Rays pass (bilaterally upsampled in composite below).
	if (god_rays_active && p_cb->sky_baked_god_rays.is_valid() && p_cb->sky_baked_god_rays_depth.is_valid()) {
		rd->draw_command_begin_label("VolumetricCloud: Sky-Baked Half-Res God Rays");
		RID gr_sh = composite_shader.version_get_shader(composite_shader_version, 2);
		RD::Uniform gu0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
		RD::Uniform gu1(RD::UNIFORM_TYPE_IMAGE, 1, p_cb->sky_baked_god_rays);
		RD::Uniform gu2(RD::UNIFORM_TYPE_IMAGE, 2, p_cb->sky_baked_god_rays_depth);
		RD::Uniform gu3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp_sampler, p_full_depth }));
		RD::Uniform gu4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp_sampler, p_cloud_shadow_rd }));
		RD::Uniform gu5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_clamp_sampler, p_trans_lut_rd }));

		RD::ComputeListID gr_cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(gr_cl, composite_pipelines[2]);
		rd->compute_list_bind_uniform_set(gr_cl, usc->get_cache(gr_sh, 0, gu0, gu1, gu2, gu3, gu4, gu5), 0);
		rd->compute_list_dispatch(gr_cl, (gr_size.x + 7) / 8, (gr_size.y + 7) / 8, 1);
		rd->compute_list_end();
		rd->draw_command_end_label();
	}

	RID gr_color_rd = (god_rays_active && p_cb->sky_baked_god_rays.is_valid()) ? p_cb->sky_baked_god_rays : p_sky_lut_rd;
	RID gr_depth_rd = (god_rays_active && p_cb->sky_baked_god_rays_depth.is_valid()) ? p_cb->sky_baked_god_rays_depth : p_sky_lut_rd;

	RID comp_sh = composite_shader.version_get_shader(composite_shader_version, 0);
	RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
	RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, p_full_color);
	RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, p_full_depth }));
	RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp_sampler, p_cb->sky_baked.tex[p_cb->sky_baked.from_slot] }));
	RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp_sampler, p_cb->sky_baked.tex[p_cb->sky_baked.to_slot] }));
	RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_clamp_sampler, p_vfog_rd }));
	RD::Uniform u6(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ linear_clamp_sampler, p_cloud_shadow_rd }));
	RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_clamp_sampler, p_trans_lut_rd }));
	RD::Uniform u8(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 8, Vector<RID>({ linear_clamp_sampler, gr_color_rd }));
	RD::Uniform u9(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 9, Vector<RID>({ linear_clamp_sampler, gr_depth_rd }));

	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, composite_pipelines[0]);
	rd->compute_list_bind_uniform_set(cl, usc->get_cache(comp_sh, 0, u0, u1, u2, u3, u4, u5, u6, u7, u8, u9), 0);
	rd->compute_list_dispatch(cl, (p_full_size.x + 7) / 8, (p_full_size.y + 7) / 8, 1);
	rd->compute_list_end();

	if (rotate_after_composite) {
		p_cb->sky_baked.rotate_slots();
		if (p_cb->sky_baked_refine_fast) {
			// Copy the refined hi-step slot into from_slot instead of aliasing slot indices (preserves 3-slot ring).
			rd->texture_copy(
					p_cb->sky_baked.tex[p_cb->sky_baked.to_slot],
					p_cb->sky_baked.tex[p_cb->sky_baked.from_slot],
					Vector3(0, 0, 0), Vector3(0, 0, 0), Vector3(baked_res, baked_res, 1), 0, 0, 0, 0);
			p_cb->sky_baked_refine_fast = false;
		}
	}
}

void VolumetricCloudsRD::_render_volumetric(
		Ref<VolumetricCloudBuffers> &p_cb,
		const CloudData *p_cd,
		const ResolvedCloudTextures &p_tex,
		RID p_cloud_rid,
		bool p_has_sky_cloud,
		int p_volume_count,
		bool p_use_hwrt_shadows,
		const LocalVector<ProbeJobGPU> &p_probe_jobs,
		const RTShadowSettings *p_rt_shadows,
		const GISettings &p_gi,
		RID p_full_color,
		RID p_full_depth,
		const Size2i &p_full_size,
		const Size2i &p_low_size,
		RID p_sky_lut_rd,
		RID p_trans_lut_rd,
		RID p_vfog_rd,
		RID p_cloud_shadow_rd,
		const RID *p_custom_ad,
		const RID *p_custom_em,
		RID p_dir_shadow_rd,
		RID p_dir_light_buf,
		RID p_shadow_atlas_rd,
		RID p_omni_light_buf,
		RID p_spot_light_buf,
		RID p_area_light_buf,
		RID p_area_atlas_rd,
		VolumetricCloudUBO &r_u) {
	RD *rd = RD::get_singleton();
	UniformSetCacheRD *usc = UniformSetCacheRD::get_singleton();
	TextureStorage *tex_storage = TextureStorage::get_singleton();

	p_cb->ensure_volumetric_buffers(p_low_size);
	const bool has_vol_sky_cloud = p_has_sky_cloud && p_cd->render_mode != 0;
	const bool use_checkerboard = has_vol_sky_cloud ? p_cd->checkerboard_rendering : GLOBAL_GET_CACHED(bool, "rendering/environment/local_volume/checkerboard_rendering");
	r_u.sky_cloud_active = has_vol_sky_cloud ? 1.0f : 0.0f;
	r_u.checkerboard_mode = use_checkerboard ? (1u + (p_cb->frame_index & 1u)) : 0u;
	r_u.history_valid = (p_cb->history_valid && p_cb->last_render_mode == p_cd->render_mode && p_cb->last_cloud_rid == p_cloud_rid && p_cb->last_checkerboard == use_checkerboard) ? 1.0f : 0.0f;
	rd->buffer_update(ubo, 0, sizeof(VolumetricCloudUBO), &r_u);

	RID default_rad = tex_storage->texture_rd_get_default(radiance_is_array ? TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK : TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	RID rad_tex = (p_gi.radiance_texture.is_valid() && rd->texture_is_valid(p_gi.radiance_texture)) ? p_gi.radiance_texture : default_rad;

	// Pass 0: Conservative Furthest-Depth Prepass (full_depth -> low_depth linear scene_dist).
	{
		RID sh = prepass_shader.version_get_shader(prepass_shader_version, 0);
		RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
		RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ linear_clamp_sampler, p_full_depth }));
		RD::Uniform u2(RD::UNIFORM_TYPE_IMAGE, 2, p_cb->low_depth);

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, prepass_pipeline);
		rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u0, u1, u2), 0);
		rd->compute_list_dispatch(cl, (p_low_size.x + 7) / 8, (p_low_size.y + 7) / 8, 1);
		rd->compute_list_end();
	}

	// Pass 0.5: Per-Volume World-Space 12x12x12 RTGI Probe Trace + 3x3x3 Gaussian Spatial Smooth.
#ifdef RAYTRACING_ENABLED
	if (!p_probe_jobs.is_empty() && gi_probes_pipelines[0].is_valid() && gi_probes_pipelines[1].is_valid() && p_rt_shadows != nullptr && p_rt_shadows->hwrt_scene != nullptr) {
		RID probe_sh = gi_probes_shader.version_get_shader(gi_probes_shader_version, 0);
		RID probe_rt_scene = p_rt_shadows->hwrt_scene->get_scene_uniform_set(probe_sh, 1);
		RID probe_rt_tex = p_rt_shadows->hwrt_scene->get_texture_uniform_set(probe_sh, 2);
		if (probe_rt_scene.is_valid() && probe_rt_tex.is_valid()) {
			_ensure_probe_atlases();
			uint32_t job_count = p_probe_jobs.size();
			LocalVector<ProbeJobGPU> jobs(p_probe_jobs);
			for (uint32_t i = 0; i < job_count; i++) {
				jobs[i].slot_meta[2] = job_count;
			}
			rd->buffer_update(probe_job_ssbo, 0, sizeof(ProbeJobGPU) * job_count, jobs.ptr());

			uint32_t gx = (GI_PROBE_RES + 3) / 4;
			uint32_t gy = (GI_PROBE_RES + 3) / 4;
			uint32_t gz = ((GI_PROBE_RES * job_count) + 3) / 4;

			// 0.5a: Trace 4 stratified spherical rays per probe + in-place temporal EMA.
			{
				LocalVector<RD::Uniform> pu;
				pu.reserve(12);
				pu.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo));
				pu.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 1, probe_history_atlas_3d));
				pu.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, probe_job_ssbo));
				pu.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp_sampler, p_trans_lut_rd })));
				pu.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 4, p_dir_light_buf.is_valid() ? p_dir_light_buf : ubo));
				pu.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 5, p_omni_light_buf));
				pu.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 6, p_spot_light_buf));
				pu.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 7, p_area_light_buf));
				pu.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 8, rad_tex));
				pu.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 9, linear_clamp_mip_sampler));
				pu.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 10, p_gi.sharc_keys_buffer.is_valid() ? p_gi.sharc_keys_buffer : volume_ssbo));
				pu.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 11, p_gi.sharc_resolved_buffer.is_valid() ? p_gi.sharc_resolved_buffer : volume_ssbo));

				RD::ComputeListID cl = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(cl, gi_probes_pipelines[0]);
				rd->compute_list_bind_uniform_set(cl, usc->get_cache_vec(probe_sh, 0, pu), 0);
				rd->compute_list_bind_uniform_set(cl, probe_rt_scene, 1);
				rd->compute_list_bind_uniform_set(cl, probe_rt_tex, 2);
				rd->compute_list_dispatch(cl, gx, gy, gz);
				rd->compute_list_end();
			}

			// 0.5b: 3x3x3 Gaussian spatial filter within each volume's 12x12x12 slot (history -> filtered).
			{
				RID smooth_sh = gi_probes_shader.version_get_shader(gi_probes_shader_version, 1);
				RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
				RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ linear_clamp_sampler, probe_history_atlas_3d }));
				RD::Uniform u2(RD::UNIFORM_TYPE_STORAGE_BUFFER, 2, probe_job_ssbo);
				RD::Uniform u3(RD::UNIFORM_TYPE_IMAGE, 3, probe_filtered_atlas_3d);

				RD::ComputeListID cl = rd->compute_list_begin();
				rd->compute_list_bind_compute_pipeline(cl, gi_probes_pipelines[1]);
				rd->compute_list_bind_uniform_set(cl, usc->get_cache(smooth_sh, 0, u0, u1, u2, u3), 0);
				rd->compute_list_dispatch(cl, gx, gy, gz);
				rd->compute_list_end();
			}
		}
	}
#endif

	// Pass 1: Physical Beer-Lambert Raymarch (low-res, optional 2x checkerboard half-width dispatch).
	{
		int rm_variant = 0;
		RID rt_scene_set;
		RID rt_texture_set;
#ifdef RAYTRACING_ENABLED
		if (p_use_hwrt_shadows && p_volume_count > 0 && p_rt_shadows != nullptr && p_rt_shadows->hwrt_scene != nullptr) {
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
		RID default_3d_white = tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE);
		RID default_3d_black = tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_3D_BLACK);
		RID default_2d_array_black = tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_2D_ARRAY_BLACK);

		LocalVector<RD::Uniform> uniforms;
		uniforms.reserve(30);
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 1, p_cb->raw_color));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_IMAGE, 2, p_cb->raw_depth));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp_sampler, p_cb->low_depth })));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp_sampler, p_sky_lut_rd })));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ p_cd->weather_map_as_mask ? linear_clamp_sampler : linear_repeat_sampler, p_tex.weather_rd })));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ linear_repeat_sampler, p_tex.shape_rd })));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_repeat_sampler, p_tex.detail_rd })));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 8, Vector<RID>({ linear_clamp_sampler, p_tex.hp1_rd })));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 9, Vector<RID>({ linear_clamp_sampler, p_tex.hp2_rd })));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 10, Vector<RID>({ linear_clamp_sampler, p_trans_lut_rd })));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 11, Vector<RID>({ linear_clamp_sampler, p_cloud_shadow_rd })));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 12, volume_ssbo));
		Vector<RID> ad_ids;
		Vector<RID> em_ids;
		for (int s = 0; s < MAX_CUSTOM_MATERIAL_SLOTS; s++) {
			ad_ids.push_back(linear_clamp_sampler);
			ad_ids.push_back(p_custom_ad[s]);
			em_ids.push_back(linear_clamp_sampler);
			em_ids.push_back(p_custom_em[s]);
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 13, ad_ids));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 14, em_ids));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 15, Vector<RID>({ linear_clamp_sampler, p_dir_shadow_rd })));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 16, p_dir_light_buf.is_valid() ? p_dir_light_buf : ubo));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 17, Vector<RID>({ linear_clamp_sampler, p_shadow_atlas_rd })));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 18, p_omni_light_buf));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 19, p_spot_light_buf));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_STORAGE_BUFFER, 20, p_area_light_buf));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 21, p_area_atlas_rd));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER, 22, linear_clamp_mip_sampler));

		// Unified GI & Environment IBL bindings (23..29).
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 23, rad_tex));
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 24, p_gi.voxel_gi_ubo.is_valid() ? p_gi.voxel_gi_ubo : dummy_voxel_gi_ubo));
		{
			RD::Uniform u_vgi;
			u_vgi.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u_vgi.binding = 25;
			for (int i = 0; i < 8; i++) {
				RID t = (p_gi.voxel_gi_textures[i].is_valid() && rd->texture_is_valid(p_gi.voxel_gi_textures[i])) ? p_gi.voxel_gi_textures[i] : default_3d_white;
				u_vgi.append_id(t);
			}
			uniforms.push_back(u_vgi);
		}
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 26, p_gi.hddagi_ubo.is_valid() ? p_gi.hddagi_ubo : dummy_hddagi_ubo));
		RID hddagi_amb = (p_gi.hddagi_ambient_tex.is_valid() && rd->texture_is_valid(p_gi.hddagi_ambient_tex)) ? p_gi.hddagi_ambient_tex : default_2d_array_black;
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_TEXTURE, 27, hddagi_amb));
		{
			RD::Uniform u_occ;
			u_occ.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
			u_occ.binding = 28;
			for (int i = 0; i < 2; i++) {
				RID t = (p_gi.hddagi_occlusion_tex[i].is_valid() && rd->texture_is_valid(p_gi.hddagi_occlusion_tex[i])) ? p_gi.hddagi_occlusion_tex[i] : default_3d_white;
				u_occ.append_id(t);
			}
			uniforms.push_back(u_occ);
		}
		RID gi_atlas_rd = probe_filtered_atlas_3d.is_valid() ? probe_filtered_atlas_3d : default_3d_black;
		uniforms.push_back(RD::Uniform(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 29, Vector<RID>({ linear_clamp_sampler, gi_atlas_rd })));

		int dispatch_x = use_checkerboard ? (((p_low_size.x + 1) / 2 + 7) / 8) : ((p_low_size.x + 7) / 8);

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, raymarch_pipelines[rm_variant]);
		rd->compute_list_bind_uniform_set(cl, usc->get_cache_vec(sh, 0, uniforms), 0);
		if (rm_variant == 1 && rt_scene_set.is_valid() && rt_texture_set.is_valid()) {
			rd->compute_list_bind_uniform_set(cl, rt_scene_set, 1);
			rd->compute_list_bind_uniform_set(cl, rt_texture_set, 2);
		}
		rd->compute_list_dispatch(cl, dispatch_x, (p_low_size.y + 7) / 8, 1);
		rd->compute_list_end();
	}

	// Pass 2: Sub-pixel Catmull-Rom Temporal Resolve + Variance Clipping (+ Checkerboard reconstruction).
	int prev_idx = p_cb->history_index;
	int curr_idx = 1 - prev_idx;
	{
		RID sh = temporal_shader.version_get_shader(temporal_shader_version, 0);
		RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
		RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ linear_clamp_sampler, p_cb->raw_color }));
		RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, p_cb->raw_depth }));
		RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp_sampler, p_cb->history_color[prev_idx] }));
		RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp_sampler, p_cb->history_depth[prev_idx] }));
		RD::Uniform u5(RD::UNIFORM_TYPE_IMAGE, 5, p_cb->history_color[curr_idx]);
		RD::Uniform u6(RD::UNIFORM_TYPE_IMAGE, 6, p_cb->history_depth[curr_idx]);
		RD::Uniform u7(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_clamp_sampler, p_cb->low_depth }));

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, temporal_pipeline);
		rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u0, u1, u2, u3, u4, u5, u6, u7), 0);
		rd->compute_list_dispatch(cl, (p_low_size.x + 7) / 8, (p_low_size.y + 7) / 8, 1);
		rd->compute_list_end();
	}

	// Pass 3: Render-Resolution Edge-Aware Spatial Denoise (reuses raw_color; skipped when strength == 0).
	RID final_cloud_color = p_cb->history_color[curr_idx];
	if (r_u.spatial_denoise_strength > 0.001f) {
		RID sh = denoise_shader.version_get_shader(denoise_shader_version, 0);
		RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
		RD::Uniform u1(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ linear_clamp_sampler, p_cb->history_color[curr_idx] }));
		RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, p_cb->history_depth[curr_idx] }));
		RD::Uniform u3(RD::UNIFORM_TYPE_IMAGE, 3, p_cb->raw_color);

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, denoise_pipeline);
		rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u0, u1, u2, u3), 0);
		rd->compute_list_dispatch(cl, (p_low_size.x + 7) / 8, (p_low_size.y + 7) / 8, 1);
		rd->compute_list_end();
		final_cloud_color = p_cb->raw_color;
	}

	// Pass 4: Depth-Aware Bilateral Upsample + Energy-Conserving Composite.
	{
		RID sh = composite_shader.version_get_shader(composite_shader_version, 1);
		RD::Uniform u0(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 0, ubo);
		RD::Uniform u1(RD::UNIFORM_TYPE_IMAGE, 1, p_full_color);
		RD::Uniform u2(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ linear_clamp_sampler, p_full_depth }));
		RD::Uniform u3(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ linear_clamp_sampler, final_cloud_color }));
		RD::Uniform u4(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ linear_clamp_sampler, p_cb->history_depth[curr_idx] }));
		RD::Uniform u5(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ linear_clamp_sampler, p_vfog_rd }));

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, composite_pipelines[1]);
		rd->compute_list_bind_uniform_set(cl, usc->get_cache(sh, 0, u0, u1, u2, u3, u4, u5), 0);
		rd->compute_list_dispatch(cl, (p_full_size.x + 7) / 8, (p_full_size.y + 7) / 8, 1);
		rd->compute_list_end();
	}

	p_cb->history_index = curr_idx;
	p_cb->history_valid = true;
	p_cb->last_checkerboard = use_checkerboard;
}

void VolumetricCloudsRD::render(const RenderDataRD *p_render_data, RID p_cloud_rid, bool p_flip_y, double p_time, const RTShadowSettings *p_rt_shadows, const GISettings *p_gi) {
	if (!is_cloud_active(p_cloud_rid) || !p_render_data || p_render_data->render_buffers.is_null() || p_render_data->reflection_probe.is_valid()) {
		if (p_render_data && p_render_data->render_buffers.is_valid()) {
			mark_inactive(p_render_data->render_buffers);
		}
		return;
	}

	const CloudData *cd = p_cloud_rid.is_valid() ? cloud_owner.get_or_null(p_cloud_rid) : nullptr;
	if (!cd) {
		cd = &_get_standalone_cloud_data();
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

	const GISettings gi_cfg = (p_gi != nullptr) ? *p_gi : GISettings();
	float gi_inject_global = MAX(GLOBAL_GET_CACHED(float, "rendering/environment/local_volume/gi_inject"), 0.0f);
	bool use_hwrt_gi = false;
#ifdef RAYTRACING_ENABLED
	if (rt_shadows_supported && gi_probes_pipelines[0].is_valid() && gi_probes_pipelines[1].is_valid() && p_rt_shadows != nullptr && p_rt_shadows->hwrt_scene != nullptr && p_rt_shadows->hwrt_scene->is_valid() && gi_cfg.use_rt_gi && gi_inject_global > 0.001f) {
		use_hwrt_gi = true;
	}
#endif

	bool has_sky_cloud = is_sky_cloud_active(p_cloud_rid);
	bool dummy_shadow = false;
	LocalVector<AABB> vol_aabbs;
	LocalVector<ProbeJobGPU> probe_jobs;
	RID custom_ad[MAX_CUSTOM_MATERIAL_SLOTS];
	RID custom_em[MAX_CUSTOM_MATERIAL_SLOTS];
	int volume_count = _gather_local_volumes(p_render_data, p_time, false, dummy_shadow, &vol_aabbs, 0.0f, custom_ad, custom_em, use_hwrt_gi, &probe_jobs);
	if (!probe_jobs.is_empty()) {
		probe_frame_counter++;
	}
	if (!has_sky_cloud && volume_count == 0) {
		cb->history_valid = false;
		return;
	}

	// Select directional lights (with physical light units & camera exposure normalization).
	DirectionalLightPick dir_lights[2];
	int dir_light_count = select_directional_lights(p_render_data, dir_lights, false, false, true);

	const float exposure_norm = (p_render_data->camera_attributes.is_valid() && RSG::camera_attributes)
			? RSG::camera_attributes->camera_attributes_get_exposure_normalization_factor(p_render_data->camera_attributes)
			: 1.0f;
	const bool physical_units = RendererSceneRenderRD::get_singleton() && RendererSceneRenderRD::get_singleton()->is_using_physical_light_units();

	// Collect cloud-overlapping OmniLight3Ds (up to 16) for high-altitude sky clouds.
	struct PointLightCandidate {
		Vector3 pos;
		float range = 0.0f;
		Color col_energy;
		float attenuation = 1.0f;
		float score = 0.0f;
	};
	PointLightCandidate point_lights[16];
	int point_light_count = 0;

	Vector3 light_cam_pos = p_render_data->scene_data->cam_transform.origin;
	LightStorage *light_storage = LightStorage::get_singleton();
	if (has_sky_cloud && light_storage && p_render_data->lights) {
		const PagedArray<RID> &lights = *p_render_data->lights;
		for (uint32_t i = 0; i < lights.size(); i++) {
			if (!light_storage->owns_light_instance(lights[i])) {
				continue;
			}
			RID base = light_storage->light_instance_get_base_light(lights[i]);
			if (!base.is_valid() || light_storage->light_get_type(base) != RSE::LIGHT_OMNI || light_storage->light_is_negative(base)) {
				continue;
			}
			float e = light_storage->light_get_param(base, RSE::LIGHT_PARAM_ENERGY);
			if (physical_units) {
				// Convert OmniLight luminous power (lumens) to luminous intensity (candela), matching LightStorage.
				e *= light_storage->light_get_param(base, RSE::LIGHT_PARAM_INTENSITY) * (1.0f / (Math::PI * 4.0f));
			}
			e *= exposure_norm;
			float range = light_storage->light_get_param(base, RSE::LIGHT_PARAM_RANGE);
			if (e <= 0.001f || range <= 0.5f) {
				continue;
			}
			Vector3 pos = light_storage->light_instance_get_base_transform(lights[i]).origin;
			float horiz_r2 = pos.x * pos.x + pos.z * pos.z;
			float alt_m = pos.y + horiz_r2 / (2.0f * 6371000.0f);
			if (alt_m + range < cd->cloud_floor || alt_m - range > cd->cloud_ceiling) {
				continue;
			}
			Color c = light_storage->light_get_color(base).srgb_to_linear();
			float atten = light_storage->light_get_param(base, RSE::LIGHT_PARAM_ATTENUATION);
			float pl_score = (e * range) / MAX(pos.distance_to(light_cam_pos), 1.0f);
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

	Vector3 sun_dir = (dir_light_count > 0) ? dir_lights[0].dir : Vector3(0.0f, 0.707f, 0.707f);
	Color sun_col = (dir_light_count > 0) ? dir_lights[0].color : Color(0.0f, 0.0f, 0.0f);
	float sun_energy = (dir_light_count > 0) ? dir_lights[0].energy : 0.0f;

	Vector3 sec_dir = (dir_light_count > 1) ? dir_lights[1].dir : Vector3(0.0f, -1.0f, 0.0f);
	Color sec_col = (dir_light_count > 1) ? dir_lights[1].color : Color(0.0f, 0.0f, 0.0f);
	float sec_energy = (dir_light_count > 1) ? dir_lights[1].energy : 0.0f;

	TextureStorage *tex_storage = TextureStorage::get_singleton();
	ERR_FAIL_NULL(tex_storage);
	ResolvedCloudTextures tex = _resolve_cloud_textures(cd);

	// Resolve optional VolumetricFog 3D map for energy-conserving Cloud <-> VolumetricFog compositing.
	RID vfog_rd = tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_3D_WHITE);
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

	AtmosphereRD *atmos = AtmosphereRD::get_singleton();
	bool use_sky_lut = atmos != nullptr && atmos->is_active() && atmos->get_sky_view_lut_rd().is_valid();
	RID sky_lut_rd = use_sky_lut ? atmos->get_sky_view_lut_rd() : tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);
	bool use_transmittance_lut = atmos != nullptr && atmos->is_active() && atmos->get_transmittance_lut_rd().is_valid();
	RID trans_lut_rd = use_transmittance_lut ? atmos->get_transmittance_lut_rd() : tex.default_white_rd;

	Size2i full_size = rb->get_internal_size();
	const bool has_vol_sky_cloud = has_sky_cloud && cd->render_mode != 0;
	int res_scale = has_vol_sky_cloud ? cd->resolution_scale : GLOBAL_GET_CACHED(int, "rendering/environment/local_volume/resolution_scale");
	int scale_div = (res_scale == 3) ? 1 : ((res_scale >= 2) ? 8 : ((res_scale == 1) ? 4 : 2));
	Size2i low_size(MAX(full_size.x / scale_div, 1), MAX(full_size.y / scale_div, 1));

	Projection correction;
	correction.set_depth_correction(p_flip_y);
	Projection curr_proj = correction * p_render_data->scene_data->view_projection[0];
	Projection inv_proj = curr_proj.inverse();
	Transform3D cam_xform = p_render_data->scene_data->cam_transform;
	Projection prev_proj = correction * p_render_data->scene_data->prev_view_projection[0];
	Projection prev_view_proj = prev_proj * Projection(p_render_data->scene_data->prev_cam_transform.affine_inverse());

	VolumetricCloudUBO u = {};
	_fill_cloud_common_ubo(u, cd, tex, p_time);
	u.exposure_scale = exposure_norm;
	if (exposure_norm != 1.0f) {
		u.ambient_color[0] *= exposure_norm;
		u.ambient_color[1] *= exposure_norm;
		u.ambient_color[2] *= exposure_norm;
	}
	_store_matrix(inv_proj, u.inv_projection);
	_store_transform(cam_xform, u.cam_transform);
	_store_matrix(prev_view_proj, u.prev_view_proj);
	_store_transform(cam_xform.affine_inverse(), u.inv_cam_transform);

	u.cam_pos[0] = cam_xform.origin.x;
	u.cam_pos[1] = cam_xform.origin.y;
	u.cam_pos[2] = cam_xform.origin.z;

	u.sun_direction[0] = sun_dir.x;
	u.sun_direction[1] = sun_dir.y;
	u.sun_direction[2] = sun_dir.z;
	u.sun_energy = sun_energy;
	u.sun_color[0] = sun_col.r;
	u.sun_color[1] = sun_col.g;
	u.sun_color[2] = sun_col.b;

	float lv_temporal_blend = CLAMP(GLOBAL_GET_CACHED(float, "rendering/environment/local_volume/temporal_blend"), 0.0f, 0.98f);
	float lv_spatial_denoise = CLAMP(GLOBAL_GET_CACHED(float, "rendering/environment/local_volume/spatial_denoise_strength"), 0.0f, 1.0f);
	u.temporal_blend = has_vol_sky_cloud ? CLAMP(cd->temporal_blend, 0.0f, 0.98f) : lv_temporal_blend;
	u.render_size[0] = low_size.x;
	u.render_size[1] = low_size.y;
	u.full_size[0] = full_size.x;
	u.full_size[1] = full_size.y;

	u.max_steps = CLAMP(cd->max_steps, 16, 256);
	u.light_steps = CLAMP(cd->light_steps, 2, 16);
	u.frame_index = cb->frame_index;
	u.spatial_denoise_strength = has_vol_sky_cloud ? CLAMP(cd->spatial_denoise_strength, 0.0f, 1.0f) : lv_spatial_denoise;

	u.sky_lut_active = use_sky_lut ? 1.0f : 0.0f;
	u.sky_baked_size[0] = cd->sky_baked_resolution;
	u.sky_baked_size[1] = cd->sky_baked_resolution;
	u.z_near = p_render_data->scene_data->z_near;
	u.z_far = p_render_data->scene_data->z_far;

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

	RID cloud_shadow_rd = (cb->shadow_map.is_valid() && cb->shadow_params.inv_size > 0.0f) ? cb->shadow_map : tex.default_white_rd;
	u.shadow_map_bounds[0] = cb->shadow_params.center_xz.x;
	u.shadow_map_bounds[1] = cb->shadow_params.center_xz.y;
	u.shadow_map_bounds[2] = (cb->shadow_map.is_valid() && cb->shadow_params.inv_size > 0.0f) ? cb->shadow_params.inv_size : 0.0f;
	u.shadow_map_bounds[3] = CLAMP(cd->shadow_strength, 0.0f, 1.0f);
	const bool god_rays_on = cd->god_rays_enabled;
	u.god_rays_intensity = god_rays_on ? MAX(cd->god_rays_intensity, 0.0f) : 0.0f;
	u.god_rays_density = god_rays_on ? CLAMP(cd->god_rays_density, 0.0f, 4.0f) : 0.0f;
	u.god_rays_max_distance = MAX(cd->god_rays_max_distance, 500.0f);
	u.god_rays_threshold = CLAMP(cd->god_rays_threshold, 0.0f, 0.85f);
	u.god_rays_shadow_darkening = god_rays_on ? CLAMP(cd->god_rays_shadow_darkening, 0.0f, 1.0f) : 0.0f;

	bool receive_shadows_global = GLOBAL_GET_CACHED(bool, "rendering/environment/local_volume/receive_shadows");
	RID dir_shadow_rd = (light_storage && light_storage->directional_shadow_get_texture().is_valid()) ? light_storage->directional_shadow_get_texture() : tex.default_white_rd;
	RID dir_light_buf = light_storage ? light_storage->get_directional_light_buffer() : RID();
	bool use_hwrt_shadows = false;
#ifdef RAYTRACING_ENABLED
	bool hwrt_ready = rt_shadows_supported && raymarch_pipelines[1].is_valid() && p_rt_shadows != nullptr && p_rt_shadows->hwrt_scene != nullptr && p_rt_shadows->hwrt_scene->is_valid();
	if (hwrt_ready && receive_shadows_global && p_rt_shadows->enabled && light_storage != nullptr && dir_light_buf.is_valid()) {
		use_hwrt_shadows = true;
	}
#endif
	bool has_raster_dir_shadows = receive_shadows_global && light_storage != nullptr && p_render_data->directional_light_count > 0 && light_storage->directional_shadow_get_texture().is_valid() && dir_light_buf.is_valid();
	u.cloud_volume_count = volume_count;
	u.sky_cloud_active = has_sky_cloud ? 1.0f : 0.0f;
	u.directional_light_count = (has_raster_dir_shadows || use_hwrt_shadows) ? MIN(p_render_data->directional_light_count, light_storage->get_max_directional_lights()) : 0;
	if (use_hwrt_shadows) {
		u.rt_shadow_flags = (p_rt_shadows->colored_translucent ? 1u : 0u) | (CLAMP(p_rt_shadows->max_translucent_bounces, 1u, 32u) << 8u);
	}

	// Populate unified Environment Ambient / Sky IBL / VoxelGI / HDDAGI / RTGI (SHaRC) parameters for LocalVolume3D.
	// Note: ambient_color_energy is scene-referred (unscaled by exposure_norm), matching RenderSceneDataRD & RTGI.
	_store_transform(Transform3D(gi_cfg.sky_inv_orientation, Vector3()), u.env_sky_inv_orientation);
	u.env_ambient_color_energy[0] = gi_cfg.ambient_color_energy.r;
	u.env_ambient_color_energy[1] = gi_cfg.ambient_color_energy.g;
	u.env_ambient_color_energy[2] = gi_cfg.ambient_color_energy.b;
	u.env_ambient_color_energy[3] = gi_cfg.bg_energy_multiplier;
	u.env_sky_params[0] = gi_cfg.radiance_border_size;
	u.env_sky_params[1] = gi_cfg.max_roughness_lod;
	u.env_sky_params[2] = gi_cfg.ibl_exposure_normalization;
	u.env_sky_params[3] = gi_cfg.ambient_color_sky_mix;
	u.gi_params[0] = gi_inject_global;
	u.gi_params[1] = gi_cfg.rt_gi_bounce_energy;
	u.gi_params[2] = MAX(gi_cfg.rt_gi_sharc_cell_size, 0.05f);
	u.gi_params[3] = MAX(gi_cfg.rt_gi_max_distance, 1.0f);
	uint32_t gi_flags = 0u;
	if (gi_cfg.use_ambient_light) {
		gi_flags |= (1u << 0);
	}
	if (gi_cfg.use_ambient_cubemap && gi_cfg.radiance_texture.is_valid()) {
		gi_flags |= (1u << 1);
	}
	if (gi_inject_global > 0.001f) {
		if (gi_cfg.voxel_gi_count > 0 && gi_cfg.voxel_gi_ubo.is_valid()) {
			gi_flags |= (1u << 2);
		}
		if (gi_cfg.use_hddagi && gi_cfg.hddagi_ubo.is_valid() && gi_cfg.hddagi_ambient_tex.is_valid()) {
			gi_flags |= (1u << 3);
		}
		if (use_hwrt_gi) {
			gi_flags |= (1u << 4);
			if (gi_cfg.use_rt_gi_sharc && gi_cfg.sharc_keys_buffer.is_valid() && gi_cfg.sharc_resolved_buffer.is_valid()) {
				gi_flags |= (1u << 5);
			}
		}
	}
	if (use_hwrt_shadows) {
		gi_flags |= (1u << 6);
	}
	u.gi_flags = gi_flags;
	u.voxel_gi_count = (gi_flags & (1u << 2)) ? MIN(gi_cfg.voxel_gi_count, 8u) : 0u;
	u.rt_gi_energy = MAX(gi_cfg.rt_gi_energy, 0.0f);
	u.rt_gi_dir_inv_pi = physical_units ? (1.0f / float(Math::PI)) : 1.0f;
	u.local_volume_quality[0] = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, "rendering/environment/local_volume/raymarch_steps"), 8, 128));
	u.local_volume_quality[1] = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, "rendering/environment/local_volume/sun_shadow_steps"), 0, 8));
	u.local_volume_quality[2] = uint32_t(CLAMP(GLOBAL_GET_CACHED(int, "rendering/environment/local_volume/local_light_shadow_steps"), 0, 6));
	float lv_clip_gamma = CLAMP(GLOBAL_GET_CACHED(float, "rendering/environment/local_volume/temporal_clip_gamma"), 0.5f, 3.0f);
	float effective_gamma = has_vol_sky_cloud ? ((volume_count > 0) ? MIN(1.5f, lv_clip_gamma) : 1.5f) : lv_clip_gamma;
	u.local_volume_quality[3] = uint32_t(Math::round(effective_gamma * 1000.0f));

	_gather_local_lights(p_render_data, vol_aabbs, light_cam_pos, u);

	RID shadow_atlas_rd = tex.default_white_rd;
	bool has_shadow_atlas = false;
	if (light_storage != nullptr && p_render_data->shadow_atlas.is_valid() && light_storage->owns_shadow_atlas(p_render_data->shadow_atlas)) {
		RID sa_tex = light_storage->shadow_atlas_get_texture(p_render_data->shadow_atlas);
		if (sa_tex.is_valid()) {
			shadow_atlas_rd = sa_tex;
			has_shadow_atlas = true;
		}
	}
	u.local_light_counts[3] = (has_shadow_atlas ? 1u : 0u) | (receive_shadows_global ? 2u : 0u);

	RID omni_light_buf = (light_storage && light_storage->get_omni_light_buffer().is_valid()) ? light_storage->get_omni_light_buffer() : volume_ssbo;
	RID spot_light_buf = (light_storage && light_storage->get_spot_light_buffer().is_valid()) ? light_storage->get_spot_light_buffer() : volume_ssbo;
	RID area_light_buf = (light_storage && light_storage->get_area_light_buffer().is_valid()) ? light_storage->get_area_light_buffer() : volume_ssbo;
	RID area_atlas_rd = (tex_storage && tex_storage->area_light_atlas_get_texture().is_valid()) ? tex_storage->area_light_atlas_get_texture() : tex_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);

	RD *rd = RD::get_singleton();
	RID full_color = rb->get_internal_texture(0);
	RID full_depth = rb->get_depth_texture(0);

	const bool run_sky_baked = (cd->render_mode == 0 && has_sky_cloud);
	const bool run_volumetric = ((cd->render_mode != 0 && has_sky_cloud) || volume_count > 0);

	rd->draw_command_begin_label("VolumetricClouds");

	if (run_sky_baked) {
		RID sky_rid = (RendererSceneRenderRD::get_singleton() != nullptr && p_render_data->environment.is_valid())
				? RendererSceneRenderRD::get_singleton()->environment_get_sky(p_render_data->environment)
				: RID();
		_render_sky_baked(cb, cd, tex, p_cloud_rid, sky_rid, sun_dir, full_color, full_depth, full_size, sky_lut_rd, trans_lut_rd, vfog_rd, cloud_shadow_rd, u);
	} else if (cb->sky_baked.is_valid()) {
		cb->free_sky_baked_buffers();
	}

	if (run_volumetric) {
		_render_volumetric(cb, cd, tex, p_cloud_rid, has_sky_cloud, volume_count, use_hwrt_shadows, probe_jobs, p_rt_shadows, gi_cfg, full_color, full_depth, full_size, low_size, sky_lut_rd, trans_lut_rd, vfog_rd, cloud_shadow_rd, custom_ad, custom_em, dir_shadow_rd, dir_light_buf, shadow_atlas_rd, omni_light_buf, spot_light_buf, area_light_buf, area_atlas_rd, u);
	} else if (cb->raw_color.is_valid() || cb->history_valid) {
		// Free unused volumetric buffers and clear stale history_valid so transparents never sample frozen clouds.
		cb->free_volumetric_buffers();
	}

	rd->draw_command_end_label();

	cb->shadow_dispatched_this_frame = false;
	cb->last_render_mode = cd->render_mode;
	cb->last_cloud_rid = p_cloud_rid;
	cb->frame_index++;
}
