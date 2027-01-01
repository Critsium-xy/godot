/**************************************************************************/
/*  volumetric_clouds.h                                                   */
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
#include "core/math/vector2.h"
#include "core/templates/hash_map.h"
#include "core/templates/rid_owner.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_composite.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_denoise.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_gi_probes.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_noise.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_prepass.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_raymarch.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_shadow.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_sky_baked.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_sky_octmap.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_temporal.glsl.gen.h"
#include "core/os/mutex.h"
#include "servers/rendering/renderer_rd/storage_rd/render_buffer_custom_data_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/rendering_device.h"
#include "servers/rendering/rendering_server_types.h"

#define RB_SCOPE_VOLUMETRIC_CLOUD SNAME("VolumetricCloud")

class RenderDataRD;

namespace RendererRD {

#ifdef RAYTRACING_ENABLED
class HWRTScene;
#endif

class VolumetricCloudsRD {
public:
	struct CloudData : public RenderingServerTypes::VolumetricCloudParams {
		uint64_t version = 1;
		mutable double accum_wind_x = 0.0;
		mutable double accum_wind_y = 0.0;
		mutable double accum_detail_wind_x = 0.0;
		mutable double accum_detail_wind_y = 0.0;
		mutable double last_wind_time = -1.0;
	};

	static constexpr int MAX_LOCAL_VOLUMES = 32;
	static constexpr int MAX_CUSTOM_MATERIAL_SLOTS = 8;
	static constexpr int GI_PROBE_RES = 12;

	struct LocalVolumeData : public RenderingServerTypes::LocalVolumeParams {
		RID scenario;
		Transform3D transform;
		bool visible = false;

		// Optional custom FogMaterial / ShaderMaterial (shader_type fog) baked into local object-space 3D textures.
		RID baked_albedo_density_3d;
		RID baked_emission_3d;
		int baked_res = 0;
		RID baked_material;
		uint64_t baked_version = 0;
		double baked_time = -1.0;
		Transform3D baked_transform;
		Vector3 baked_size;
		int baked_shape = -1;

		// Persistent per-volume 3D RTGI irradiance probe slot in probe_history_atlas_3d / probe_filtered_atlas_3d.
		int rt_gi_slot = -1;
		uint32_t rt_gi_frames = 0;
		uint32_t rt_gi_last_frame = 0;
		Transform3D rt_gi_last_transform;
		Vector3 rt_gi_last_size;
	};

	struct ProbeJobGPU {
		float l2w_row0[4];
		float l2w_row1[4];
		float l2w_row2[4];
		float half_size_blend[4];
		uint32_t slot_meta[4];
	};
	static_assert(sizeof(ProbeJobGPU) == 80);

	// Must stay layout-identical to scene_forward_clustered_inc.glsl::LocalVolShadowGPU (160 bytes).
	struct LocalVolumeGPU {
		float inv_xform_row0[4]; // world-to-local row 0 (xyz = basis row 0, w = tx)
		float inv_xform_row1[4]; // world-to-local row 1 (xyz = basis row 1, w = ty)
		float inv_xform_row2[4]; // world-to-local row 2 (xyz = basis row 2, w = tz)
		float half_size_shape[4]; // xyz = half_size, w = float(shape)
		float density_cov_fade_blend[4]; // x = density, y = coverage, z = edge_fade, w = float(blend_mode)
		float albedo_scale[4]; // rgb = linear albedo, w = noise_scale
		float wind_detail_shadow[4]; // xy = wind_offset, z = detail_erosion, w = shadow_strength (0 = no shadow)
		float shadow_optical[4]; // x = shadow_softness, y = absorption, z = anisotropy, w = emission_threshold
		float emission_rgb_energy[4]; // rgb = linear emission * energy, w = emission_energy
		float custom_params[4]; // x = material_slot (-1 = procedural, 0..7 = baked FogMaterial), y = receive_shadow (0/1), z = receive_gi (0/1), w = rt_gi_slot (-1 = none, 0..31)
	};
	static_assert(sizeof(LocalVolumeGPU) == 160);

	struct CloudShadowParams {
		bool active = false;
		RID shadow_map;
		Vector2 center_xz;
		float inv_size = 0.0f; // 1.0 / (2.0 * radius)
		float cloud_floor = 1500.0f;
		float cloud_ceiling = 7500.0f;
		Vector3 light_dir = Vector3(0.0f, 1.0f, 0.0f);
		bool pcf_filter = true;

		// Dedicated 3D height-sliced shadow volume for ground-level LocalVolume3D nodes.
		bool vol_active = false;
		RID vol_shadow_map;
		Vector2 vol_center_xz;
		float vol_inv_size = 0.0f;
		float vol_min_y = 0.0f;
		float vol_max_y = 1.0f;

		// Analytical local-light shadow data for LocalVolume3D (independent of directional light / sun).
		int local_vol_shadow_count = 0;
		RID local_vol_shadow_ssbo;
		RID local_vol_shape_tex;
		RID local_vol_custom_ad[MAX_CUSTOM_MATERIAL_SLOTS];
		Vector3 local_vol_shadow_bounds_center;
		float local_vol_shadow_bounds_radius = 0.0f;

		void clear_local_vol_shadows() {
			local_vol_shadow_count = 0;
			local_vol_shadow_ssbo = RID();
			local_vol_shape_tex = RID();
			for (int s = 0; s < MAX_CUSTOM_MATERIAL_SLOTS; s++) {
				local_vol_custom_ad[s] = RID();
			}
			local_vol_shadow_bounds_center = Vector3();
			local_vol_shadow_bounds_radius = 0.0f;
		}
	};

	struct DirectionalLightPick {
		Vector3 dir = Vector3(0.0f, 0.707f, 0.707f);
		Color color = Color(0.0f, 0.0f, 0.0f);
		float energy = 0.0f;
		float score = -1.0f;
	};

	struct RTShadowSettings {
		bool enabled = false;
		bool colored_translucent = false;
		uint32_t max_translucent_bounces = 8;
#ifdef RAYTRACING_ENABLED
		HWRTScene *hwrt_scene = nullptr;
#endif
	};

	struct GISettings {
		// WorldEnvironment Ambient & Sky Radiance IBL.
		bool use_ambient_light = false;
		bool use_ambient_cubemap = false;
		Color ambient_color_energy = Color(0.0f, 0.0f, 0.0f, 1.0f);
		float bg_energy_multiplier = 1.0f;
		float ambient_color_sky_mix = 1.0f;
		float ibl_exposure_normalization = 1.0f;
		float radiance_border_size = 0.0f;
		float max_roughness_lod = 5.0f;
		Basis sky_inv_orientation;
		RID radiance_texture;

		// VoxelGI (camera-relative 3D mipmap textures).
		uint32_t voxel_gi_count = 0;
		RID voxel_gi_ubo;
		RID voxel_gi_textures[8];

		// HDDAGI / SDFGI (camera-relative ambient probe 2DArray + occlusion 3D[2]).
		bool use_hddagi = false;
		RID hddagi_ubo;
		RID hddagi_ambient_tex;
		RID hddagi_occlusion_tex[2];

		// RTGI (HWRT spherical rays + SHaRC world-space radiance cache).
		bool use_rt_gi = false;
		bool use_rt_gi_sharc = false;
		float rt_gi_energy = 1.0f;
		float rt_gi_bounce_energy = 0.85f;
		float rt_gi_sharc_cell_size = 0.35f;
		float rt_gi_max_distance = 40.0f;
		RID sharc_keys_buffer;
		RID sharc_resolved_buffer;
	};

	// Reusable triple-buffered tiled octahedral cache (used by both Sky-Baked mode and Sky IBL reflection cache).
	struct TiledOctmapCache {
		int size = 0;
		RID tex[3];
		int write_slot = 0;
		int from_slot = 1;
		int to_slot = 2;
		int tile_idx = 0;
		float blend = 1.0f;
		bool needs_full_init = true;

		void ensure(int p_size);
		void free_textures();
		void rotate_slots();
		bool is_valid() const { return tex[0].is_valid(); }
	};

	class VolumetricCloudBuffers : public RenderBufferCustomDataRD {
		GDCLASS(VolumetricCloudBuffers, RenderBufferCustomDataRD);

	public:
		// Volumetric mode per-viewport textures.
		Size2i render_size;
		RID low_depth;
		RID raw_color;
		RID raw_depth;
		RID history_color[2];
		RID history_depth[2];
		int history_index = 0;
		bool history_valid = false;
		bool last_checkerboard = false;

		// Sky-Baked mode per-viewport triple-buffered octahedral cache.
		TiledOctmapCache sky_baked;
		bool sky_baked_fast_preview = false;
		bool sky_baked_refine_fast = false;
		int sky_baked_tiles_per_frame = 1;
		int sky_baked_fast_sun_frames = 0;
		double sky_baked_last_tile_wall_time = -1e9;
		double sky_baked_last_frame_wall_time = -1.0;

		// Frozen per-cycle snapshot for Sky-Baked strided tile coherence (prevents wind/camera/sun shear seams).
		int sky_baked_cycle_grid_dim = 0;
		float sky_baked_cycle_cam_pos[3] = { 0.0f, 0.0f, 0.0f };
		float sky_baked_cycle_wind_offset[2] = { 0.0f, 0.0f };
		float sky_baked_cycle_detail_wind_offset[2] = { 0.0f, 0.0f };
		float sky_baked_cycle_time = 0.0f;
		float sky_baked_cycle_sun_dir[3] = { 0.0f, 0.707f, 0.707f };
		float sky_baked_cycle_sun_color[3] = { 1.0f, 1.0f, 1.0f };
		float sky_baked_cycle_sun_energy = 1.0f;
		float sky_baked_cycle_sec_dir[3] = { 0.0f, -1.0f, 0.0f };
		float sky_baked_cycle_sec_color[3] = { 0.0f, 0.0f, 0.0f };
		float sky_baked_cycle_sec_energy = 0.0f;
		float sky_baked_cycle_ambient_color[3] = { 0.0f, 0.0f, 0.0f };

		// Sky-Baked half-resolution God Rays buffers (allocated lazily when god rays are active).
		Size2i sky_baked_god_rays_size;
		RID sky_baked_god_rays;
		RID sky_baked_god_rays_depth;

		// 2D World-Space Sky Cloud Shadow Map (R16F) & 3D Height-Sliced LocalVolume3D Shadow Volume (R16F).
		static constexpr int SHADOW_READBACK_SIZE = 32;
		int shadow_map_size = 0;
		int vol_shadow_size = 0;
		int vol_shadow_slices = 0;
		RID shadow_map;
		RID vol_shadow_map;
		RID shadow_readback_buf;
		bool shadow_readback_in_flight = false;
		uint64_t shadow_readback_generation = 0;
		mutable Mutex shadow_readback_mutex;
		bool shadow_readback_valid = false;
		Vector<float> shadow_readback_samples;
		Vector2 shadow_readback_center_xz;
		float shadow_readback_inv_size = 0.0f;
		float shadow_readback_cloud_floor = 0.0f;
		float shadow_readback_cloud_ceiling = 0.0f;
		Vector3 shadow_readback_sun_dir = Vector3(0.0f, 1.0f, 0.0f);
		CloudShadowParams shadow_params;

		// Time-gated 2D sky shadow map state (avoids redundant 512x512 full dispatches at high FPS).
		bool shadow_map_valid = false;
		bool shadow_dispatched_this_frame = false;
		Vector2 shadow_last_center_xz;
		float shadow_last_radius = 0.0f;
		float shadow_last_strength = -1.0f;
		Vector3 shadow_last_sun_dir = Vector3(0.0f, 0.0f, 0.0f);
		RID shadow_last_cloud_rid;
		uint64_t shadow_last_cloud_version = 0;
		double shadow_last_update_wall_time = -1e9;
		double shadow_last_sim_time = -1e9;

		uint32_t frame_index = 0;
		int last_render_mode = -1;
		RID last_cloud_rid;
		uint64_t last_cloud_version = 0;
		Vector3 last_sun_dir = Vector3(0.0f, 0.0f, 0.0f);

		void ensure_volumetric_buffers(const Size2i &p_size);
		void free_volumetric_buffers();
		void ensure_sky_baked_god_rays_buffers(const Size2i &p_size);
		void free_sky_baked_god_rays_buffers();
		void free_sky_baked_buffers();
		void ensure_shadow_map(int p_size);
		void free_shadow_map();
		void invalidate_shadow_readback();
		void ensure_vol_shadow_map(int p_size, int p_slices);
		void free_vol_shadow_map();
		void free_buffers();

		virtual void configure(RenderSceneBuffersRD *p_render_buffers) override {
			free_volumetric_buffers();
			free_sky_baked_god_rays_buffers();
		}
		virtual void free_data() override { free_buffers(); }

		~VolumetricCloudBuffers() { free_buffers(); }
	};

private:
	static VolumetricCloudsRD *singleton;

	struct VolumetricCloudUBO {
		float inv_projection[16];
		float cam_transform[16];
		float prev_view_proj[16];

		float cam_pos[3];
		float time;

		float sun_direction[3];
		float sun_energy;

		float sun_color[3];
		float coverage;

		float ambient_color[3];
		float ambient_sky_affect;

		float density;
		float cloud_floor;
		float cloud_ceiling;
		float cloud_scale;

		float vertical_noise_detail;
		float detail_erosion;
		float detail_inversion_height;
		float coverage_density_influence;

		float curl_strength;
		float cloud_type_influence;
		float cloud_type_scale;
		float cloud_type_bias;

		float cloud_type_contrast;
		float light_absorption;
		float powder_strength;
		float anisotropy;

		float back_anisotropy;
		int32_t multi_scatter_octaves;
		float aerial_perspective_distance;
		float temporal_blend;

		float wind_offset[2];
		float detail_wind_offset[2];

		int32_t render_size[2];
		int32_t full_size[2];

		int32_t max_steps;
		int32_t light_steps;
		uint32_t frame_index;
		float spatial_denoise_strength;

		float sky_lut_active;
		float sky_baked_blend;
		int32_t tile_offset[2];

		int32_t tile_size[2];
		int32_t sky_baked_size[2];

		float history_valid;
		float z_near;
		float z_far;
		float earth_radius_m;

		float sharpness;
		float weather_map_as_mask;
		float weather_map_world_size;
		float ambient_occlusion_strength;

		float silver_lining_intensity;
		float has_height_profile_1;
		float has_height_profile_2;
		float exposure_scale;

		float secondary_light_dir[3];
		float secondary_light_energy;

		float secondary_light_color[3];
		int32_t point_light_count;

		float atmos_earth_radius_km;
		float atmos_thickness_km;
		float transmittance_lut_active;
		uint32_t rt_shadow_flags;

		float point_light_pos_range[16][4];
		float point_light_color_energy[16][4];

		float volumetric_fog_enabled;
		float volumetric_fog_inv_length;
		float volumetric_fog_inv_detail_spread;
		float volumetric_fog_sky_affect;

		float shadow_map_bounds[4];
		float god_rays_intensity;
		float god_rays_density;
		float god_rays_max_distance;
		float god_rays_threshold;

		float god_rays_shadow_darkening;
		int32_t cloud_volume_count;
		float sky_cloud_active;
		uint32_t directional_light_count;

		float inv_cam_transform[16];

		uint32_t local_light_counts[4]; // x = omni (<=16), y = spot (<=8), z = area (<=8), w = shadow_flags (bit0 = shadow_atlas_valid, bit1 = receive_shadows)
		uint32_t local_omni_indices[16];
		uint32_t local_spot_indices[8];
		uint32_t local_area_indices[8];

		float weather_noise_scale;
		float shape_noise_scale;
		float detail_noise_scale;
		uint32_t checkerboard_mode; // 0 = off, 1 = even parity (x+y)&1==0, 2 = odd parity (x+y)&1==1

		// Unified Environment Ambient / Sky IBL / VoxelGI / HDDAGI / RTGI (SHaRC) parameters for LocalVolume3D.
		float env_sky_inv_orientation[16];
		float env_ambient_color_energy[4]; // rgb = linear env ambient * energy, a = bg_energy_multiplier
		float env_sky_params[4]; // x = radiance_border_size, y = max_roughness_lod, z = ibl_exposure_norm, w = ambient_color_sky_mix
		float gi_params[4]; // x = gi_inject, y = rt_gi_bounce_energy, z = rt_gi_sharc_cell_size, w = rt_gi_max_distance
		uint32_t gi_flags; // bit0=env_ambient, bit1=env_sky_cubemap, bit2=voxel_gi, bit3=hddagi, bit4=rt_gi, bit5=rt_gi_sharc, bit6=rt_shadows
		uint32_t voxel_gi_count;
		float rt_gi_energy;
		float rt_gi_dir_inv_pi; // 1/PI in physical light units (lux -> diffuse radiance), 1.0 in non-physical (already pre-divided)
		uint32_t local_volume_quality[4]; // x = max_raymarch_steps, y = sun_shadow_steps, z = local_light_shadow_steps, w = temporal_clip_gamma * 1000
		int32_t sky_baked_tile_stride[2]; // 8x8 workgroup block stride for strided Sky-Baked / reflection octmap updates
		int32_t god_rays_size[2]; // Half-res Sky-Baked god rays buffer size (0 = disabled/fallback)
	};

	mutable RID_Owner<CloudData, true> cloud_owner;
	mutable RID_Owner<LocalVolumeData, true> volume_owner;
	RID active_scenario;

	// Shaders & pipelines.
	VolumetricCloudNoiseShaderRD noise_shader;
	RID noise_shader_version;
	RID noise_pipelines[4]; // 0 = shape 3D, 1 = detail 3D, 2 = weather 2D, 3 = 3D mip downsample

	VolumetricCloudPrepassShaderRD prepass_shader;
	RID prepass_shader_version;
	RID prepass_pipeline;

	VolumetricCloudSkyBakedShaderRD sky_baked_shader;
	RID sky_baked_shader_version;
	RID sky_baked_pipeline;

	VolumetricCloudRaymarchShaderRD raymarch_shader;
	RID raymarch_shader_version;
	RID raymarch_pipelines[2]; // 0 = standard PSSM, 1 = HWRT RT shadows
	bool rt_shadows_supported = false;

	VolumetricCloudTemporalShaderRD temporal_shader;
	RID temporal_shader_version;
	RID temporal_pipeline;

	VolumetricCloudDenoiseShaderRD denoise_shader;
	RID denoise_shader_version;
	RID denoise_pipeline;

	VolumetricCloudGiProbesShaderRD gi_probes_shader;
	RID gi_probes_shader_version;
	RID gi_probes_pipelines[2]; // 0 = MODE_TRACE_PROBES, 1 = MODE_SMOOTH_PROBES

	VolumetricCloudCompositeShaderRD composite_shader;
	RID composite_shader_version;
	RID composite_pipelines[3]; // 0 = SKY_BAKED, 1 = VOLUMETRIC, 2 = SKY_BAKED_GOD_RAYS

	VolumetricCloudShadowShaderRD shadow_shader;
	RID shadow_shader_version;
	RID shadow_pipelines[3]; // 0 = SKY_2D, 1 = VOLUME_3D, 2 = SKY_READBACK

	VolumetricCloudSkyOctmapShaderRD sky_octmap_shader;
	RID sky_octmap_shader_version;
	RID sky_octmap_pipeline;

	RID ubo;
	RID volume_ssbo;
	RID shadow_volume_ssbo;
	RID dummy_voxel_gi_ubo;
	RID dummy_hddagi_ubo;
	RID probe_job_ssbo;
	RID probe_history_atlas_3d;
	RID probe_filtered_atlas_3d;
	bool probe_slot_used[MAX_LOCAL_VOLUMES] = {};
	uint32_t probe_frame_counter = 0;
	RID linear_repeat_sampler;
	RID linear_clamp_sampler;
	RID linear_clamp_mip_sampler;
	bool radiance_is_array = false;

	// Lazy procedural noise textures (generated once on first cloud render).
	static constexpr int SHAPE_3D_MIP_LEVELS = 4;
	RID default_shape_3d;
	RID default_shape_3d_mips[SHAPE_3D_MIP_LEVELS];
	RID default_detail_3d;
	RID default_weather_2d;
	bool noises_generated = false;
	bool initialized = false;

	// Per-sky decoupled 192x192 triple-buffered 4-frame coherent cloud reflection caches (~0.04 ms/frame).
	// Keyed by Sky RID so multi-viewport / split-screen / SubViewport never thrash each other.
	static constexpr int REFL_OCTMAP_SIZE = 192;
	struct ReflectionCacheEntry {
		TiledOctmapCache octmap;
		RID last_cloud_rid;
		uint64_t last_cloud_version = 0;
		Vector3 last_sun_dir = Vector3(0.0f, 0.0f, 0.0f);
		Color last_primary_color = Color(-1.0f, -1.0f, -1.0f);
		float last_primary_energy = -1.0f;
		Vector3 last_secondary_dir = Vector3(0.0f, 0.0f, 0.0f);
		Color last_secondary_color = Color(-1.0f, -1.0f, -1.0f);
		float last_secondary_energy = -1.0f;
		Vector3 cycle_cam_pos;
		double cycle_time = 0.0;
		float cycle_wind_offset[2] = { 0.0f, 0.0f };
		float cycle_detail_wind_offset[2] = { 0.0f, 0.0f };
		Vector3 cycle_sun_dir = Vector3(0.0f, 0.707f, 0.707f);
		Color cycle_primary_color = Color(1.0f, 1.0f, 1.0f);
		float cycle_primary_energy = 1.0f;
		Vector3 cycle_secondary_dir = Vector3(0.0f, -1.0f, 0.0f);
		Color cycle_secondary_color = Color(0.0f, 0.0f, 0.0f);
		float cycle_secondary_energy = 0.0f;
		Vector3 last_cam_pos;
		double last_tile_wall_time = -1e9;
		double last_sky_dirty_wall_time = -1e9;
	};
	HashMap<RID, ReflectionCacheEntry> refl_caches;

	struct ResolvedCloudTextures {
		RID weather_rd;
		RID shape_rd;
		RID detail_rd;
		RID hp1_rd;
		RID hp2_rd;
		RID default_white_rd;
		bool has_hp1 = false;
		bool has_hp2 = false;
	};

	static void _free_rd(RID &r_rid);
	static const CloudData &_get_standalone_cloud_data();
	void _ensure_default_noises();
	void _ensure_probe_atlases();
	int _alloc_probe_slot();
	void _free_probe_slot(int p_slot);
	void _free_volume_baked_textures(LocalVolumeData *p_vd);
	ResolvedCloudTextures _resolve_cloud_textures(const CloudData *p_cd) const;
	void _fill_cloud_common_ubo(VolumetricCloudUBO &r_u, const CloudData *p_cd, const ResolvedCloudTextures &p_tex, double p_time) const;
	void _dispatch_sky_baked(RID p_target_tex, const CloudData *p_cd, const ResolvedCloudTextures &p_tex, RID p_sky_lut_rd, RID p_trans_lut_rd, int p_wg_x, int p_wg_y);
	int _gather_local_volumes(const RenderDataRD *p_render_data, double p_time, bool p_for_shadow, bool &r_has_shadow_volumes, LocalVector<AABB> *r_out_aabbs = nullptr, float p_max_shadow_distance = 0.0f, RID *r_custom_ad = nullptr, RID *r_custom_em = nullptr, bool p_use_hwrt_gi = false, LocalVector<ProbeJobGPU> *r_probe_jobs = nullptr);
	void _gather_local_lights(const RenderDataRD *p_render_data, const LocalVector<AABB> &p_vol_aabbs, const Vector3 &p_cam_pos, VolumetricCloudUBO &r_u) const;
	void _render_sky_baked(Ref<VolumetricCloudBuffers> &p_cb, const CloudData *p_cd, const ResolvedCloudTextures &p_tex, RID p_cloud_rid, RID p_sky_rid, const Vector3 &p_sun_dir, RID p_full_color, RID p_full_depth, const Size2i &p_full_size, RID p_sky_lut_rd, RID p_trans_lut_rd, RID p_vfog_rd, RID p_cloud_shadow_rd, VolumetricCloudUBO &r_u);
	void _render_volumetric(Ref<VolumetricCloudBuffers> &p_cb, const CloudData *p_cd, const ResolvedCloudTextures &p_tex, RID p_cloud_rid, bool p_has_sky_cloud, int p_volume_count, bool p_use_hwrt_shadows, const LocalVector<ProbeJobGPU> &p_probe_jobs, const RTShadowSettings *p_rt_shadows, const GISettings &p_gi, RID p_full_color, RID p_full_depth, const Size2i &p_full_size, const Size2i &p_low_size, RID p_sky_lut_rd, RID p_trans_lut_rd, RID p_vfog_rd, RID p_cloud_shadow_rd, const RID *p_custom_ad, const RID *p_custom_em, RID p_dir_shadow_rd, RID p_dir_light_buf, RID p_shadow_atlas_rd, RID p_omni_light_buf, RID p_spot_light_buf, RID p_area_light_buf, RID p_area_atlas_rd, VolumetricCloudUBO &r_u);
	static void _store_matrix(const Projection &p_mat, float *r_out);
	static void _store_transform(const Transform3D &p_xform, float *r_out);

public:
	static VolumetricCloudsRD *get_singleton() { return singleton; }

	// Unified top-2 directional light selection shared by shadow map, main volumetric render, and sky reflection cache.
	static int select_directional_lights(const RenderDataRD *p_render_data, DirectionalLightPick r_out[2], bool p_skip_sky_only, bool p_skip_light_only, bool p_apply_exposure);

	void init();
	void cleanup();

	RID allocate_rid();
	void initialize_rid(RID p_rid);
	bool owns_rid(RID p_rid) const { return cloud_owner.owns(p_rid); }
	void free_rid(RID p_rid);
	void set_parameters(RID p_rid, const RenderingServerTypes::VolumetricCloudParams &p_params);
	const CloudData *get_cloud_data(RID p_rid) const { return cloud_owner.get_or_null(p_rid); }

	RID allocate_volume_rid();
	void initialize_volume_rid(RID p_rid);
	bool owns_volume_rid(RID p_rid) const { return volume_owner.owns(p_rid); }
	void free_volume_rid(RID p_rid);
	void set_volume_transform(RID p_rid, const Transform3D &p_transform);
	void set_volume_visible(RID p_rid, bool p_visible);
	void set_volume_scenario(RID p_rid, RID p_scenario);
	void set_volume_parameters(RID p_rid, const RenderingServerTypes::LocalVolumeParams &p_params);
	void set_active_scenario(RID p_scenario) { active_scenario = p_scenario; }

	bool is_sky_cloud_active(RID p_cloud_rid) const;
	bool is_sky_ibl_active(RID p_cloud_rid) const;
	bool has_visible_local_volumes() const;
	bool is_cloud_active(RID p_cloud_rid) const;
	float get_sky_reflection_affect(RID p_cloud_rid) const;
	float get_sky_ambient_affect(RID p_cloud_rid) const;

	// Clears stale temporal history and shadow state when clouds/volumes are inactive (or in Path Tracing).
	void mark_inactive(const Ref<RenderSceneBuffersRD> &p_render_buffers, bool p_clear_shadows = false) const;

	struct TransparentOcclusionData {
		bool active = false;
		RID color_tex; // rgb = cloud radiance, a = transmittance T
		RID depth_tex; // r = weighted cloud_dist (m), g = scene_dist (m)
	};

	static void _on_shadow_readback(const PackedByteArray &p_data, Ref<VolumetricCloudBuffers> p_cb, Vector2 p_center_xz, float p_inv_size, float p_cloud_floor, float p_cloud_ceiling, Vector3 p_sun_dir, uint64_t p_generation);

	void render_shadow_map(const RenderDataRD *p_render_data, RID p_cloud_rid, double p_time);
	CloudShadowParams get_shadow_params(const Ref<RenderSceneBuffersRD> &p_render_buffers) const;
	float sample_cloud_shadow(const Ref<RenderSceneBuffersRD> &p_render_buffers, const Vector3 &p_world_pos) const;
	RID get_shadow_volume_ssbo() const { return shadow_volume_ssbo; }
	TransparentOcclusionData get_transparent_occlusion_data(const Ref<RenderSceneBuffersRD> &p_render_buffers) const;

	void free_reflection_cache(RID p_sky_rid);

	// Amortized 1-tile/frame (4-frame cycle) update of the per-sky 192x192 triple-buffered cloud reflection cache.
	bool update_reflection_cache(
			RID p_sky_rid,
			RID p_cloud_rid,
			const RenderDataRD *p_render_data,
			const Vector3 &p_cam_pos,
			double p_time);

	// Fast 4-tap prefiltered cross-fade composite of the cached 192x192 cloud reflection snapshots onto SkyRD's radiance octmap.
	void composite_to_sky_octmap(
			RID p_sky_rid,
			RID p_octmap_view,
			const Size2i &p_octmap_size,
			float p_border_size_y,
			float p_exposure_scale,
			const Basis &p_sky_orientation,
			RID p_cloud_rid,
			float p_cloud_affect = 1.0f,
			float p_hdr_limit_ratio = 0.0f);

	void render(const RenderDataRD *p_render_data, RID p_cloud_rid, bool p_flip_y, double p_time, const RTShadowSettings *p_rt_shadows = nullptr, const GISettings *p_gi = nullptr);

	VolumetricCloudsRD();
	~VolumetricCloudsRD();
};

} // namespace RendererRD
