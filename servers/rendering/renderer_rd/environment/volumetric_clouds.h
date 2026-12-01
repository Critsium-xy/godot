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

#include "core/math/color.h"
#include "core/math/projection.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2.h"
#include "core/templates/rid_owner.h"
#include "core/variant/dictionary.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_composite.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_denoise.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_noise.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_prepass.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_raymarch.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_shadow.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_sky_baked.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_sky_octmap.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/volumetric_cloud_temporal.glsl.gen.h"
#include "servers/rendering/renderer_rd/storage_rd/render_buffer_custom_data_rd.h"
#include "servers/rendering/renderer_rd/storage_rd/render_scene_buffers_rd.h"
#include "servers/rendering/rendering_device.h"

#define RB_SCOPE_VOLUMETRIC_CLOUD SNAME("VolumetricCloud")

class RenderDataRD;

namespace RendererRD {

#ifdef RAYTRACING_ENABLED
class HWRTScene;
#endif

class VolumetricCloudsRD {
public:
	struct CloudData {
		bool enabled = true;
		int render_mode = 1; // 0 = SKY_BAKED, 1 = VOLUMETRIC

		float coverage = 0.54f;
		float density = 0.22f;
		float sharpness = 0.72f;
		float cloud_floor = 1500.0f;
		float cloud_ceiling = 7500.0f;
		float cloud_scale = 1.0f;
		float weather_noise_scale = 48000.0f;
		float shape_noise_scale = 7500.0f;
		float detail_noise_scale = 1200.0f;
		float vertical_noise_detail = 1.0f;

		float detail_erosion = 0.42f;
		float detail_inversion_height = 2.0f;
		float coverage_density_influence = 0.25f;
		float curl_strength = 0.45f;
		float cloud_type_influence = 0.25f;
		float cloud_type_scale = 0.41f;
		float cloud_type_bias = 0.0f;
		float cloud_type_contrast = 1.5f;

		bool weather_map_as_mask = false;
		float weather_map_world_size = 32000.0f;

		float light_absorption = 1.15f;
		float powder_strength = 0.65f;
		float anisotropy = 0.60f;
		float back_anisotropy = -0.25f;
		int multi_scatter_octaves = 3;
		float ambient_occlusion_strength = 0.65f;
		float silver_lining_intensity = 0.55f;
		Color ambient_color = Color(0.58f, 0.68f, 0.85f, 1.0f);
		float ambient_sky_affect = 0.85f;
		float aerial_perspective_distance = 65000.0f;
		bool sky_ibl_enabled = true;
		float sky_reflection_affect = 1.0f;
		float sky_ambient_affect = 0.30f;

		Vector2 wind_direction = Vector2(1.0f, 0.3f);
		float wind_speed = 25.0f;
		float detail_wind_speed = 8.0f;

		bool cast_shadows = true;
		int shadow_map_size = 512;
		float shadow_coverage_radius = 16000.0f;
		float shadow_strength = 0.85f;
		bool shadow_pcf_filter = true;
		bool god_rays_enabled = true;
		float god_rays_intensity = 0.35f;
		float god_rays_density = 0.40f;
		float god_rays_max_distance = 16000.0f;
		float god_rays_threshold = 0.08f;
		float god_rays_shadow_darkening = 0.35f;

		int resolution_scale = 0; // 0 = Half, 1 = Quarter, 2 = Eighth
		bool checkerboard_rendering = false;
		int max_steps = 64;
		int light_steps = 6;
		float temporal_blend = 0.92f;
		float spatial_denoise_strength = 0.65f;
		int sky_baked_resolution = 768;
		int sky_baked_update_frames = 64;

		RID weather_map;
		RID height_profile_1;
		RID height_profile_2;
		RID shape_noise;
		RID detail_noise;

		uint64_t version = 1;
	};

	static constexpr int MAX_CLOUD_VOLUMES = 32;
	static constexpr int MAX_CUSTOM_MATERIAL_SLOTS = 8;

	struct CloudVolumeData {
		RID scenario;
		Transform3D transform;
		bool visible = false;
		int shape = 1; // 0 = BOX, 1 = ELLIPSOID, 2 = CYLINDER
		int blend_mode = 0; // 0 = ADD, 1 = SUBTRACT
		Vector3 size = Vector3(40.0f, 15.0f, 40.0f);
		float edge_fade = 0.35f;
		float density = 0.06f;
		float coverage = 0.70f;
		float noise_scale = 1.0f;
		float detail_erosion = 0.35f;
		Color albedo_color = Color(1.0f, 1.0f, 1.0f, 1.0f);
		float absorption = 1.0f;
		float anisotropy = 0.60f;
		Color emission_color = Color(1.0f, 0.42f, 0.08f, 1.0f);
		float emission_energy = 0.0f;
		float emission_threshold = 0.45f;
		Vector2 wind_direction = Vector2(1.0f, 0.0f);
		float wind_speed = 2.0f;
		bool cast_shadow = true;
		bool receive_shadow = true;
		float shadow_strength = 0.85f;
		float shadow_softness = 0.45f;

		// Optional custom FogMaterial / ShaderMaterial (shader_type fog) baked into local object-space 3D textures.
		RID material;
		int bake_resolution = 64;
		RID baked_albedo_density_3d;
		RID baked_emission_3d;
		int baked_res = 0;
		RID baked_material;
		uint64_t baked_version = 0;
		double baked_time = -1.0;
		Transform3D baked_transform;
		Vector3 baked_size;
		int baked_shape = -1;
	};

	struct CloudVolumeGPU {
		float inv_xform_row0[4]; // world-to-local row 0 (xyz = basis row 0, w = tx)
		float inv_xform_row1[4]; // world-to-local row 1 (xyz = basis row 1, w = ty)
		float inv_xform_row2[4]; // world-to-local row 2 (xyz = basis row 2, w = tz)
		float half_size_shape[4]; // xyz = half_size, w = float(shape)
		float density_cov_fade_blend[4]; // x = density, y = coverage, z = edge_fade, w = float(blend_mode)
		float albedo_scale[4]; // rgb = linear albedo, w = noise_scale
		float wind_detail_shadow[4]; // xy = wind_offset, z = detail_erosion, w = shadow_strength (0 = no shadow)
		float shadow_optical[4]; // x = shadow_softness, y = absorption, z = anisotropy, w = emission_threshold
		float emission_rgb_energy[4]; // rgb = linear emission * energy, w = emission_energy
		float custom_params[4]; // x = material_slot (-1 = procedural, 0..7 = baked FogMaterial), yzw = reserved
	};
	static_assert(sizeof(CloudVolumeGPU) == 160);

	struct CloudShadowParams {
		bool active = false;
		RID shadow_map;
		Vector2 center_xz;
		float inv_size = 0.0f; // 1.0 / (2.0 * radius)
		float cloud_floor = 1500.0f;
		float cloud_ceiling = 7500.0f;
		Vector3 light_dir = Vector3(0.0f, 1.0f, 0.0f);
		bool pcf_filter = true;

		// Dedicated 3D height-sliced shadow volume for ground-level CloudVolume3D nodes.
		bool vol_active = false;
		RID vol_shadow_map;
		Vector2 vol_center_xz;
		float vol_inv_size = 0.0f;
		float vol_min_y = 0.0f;
		float vol_max_y = 1.0f;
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

		// Sky-Baked mode per-viewport triple-buffered octahedral textures.
		int sky_baked_size = 0;
		RID sky_baked_tex[3];
		int sky_baked_write_slot = 0;
		int sky_baked_from_slot = 1;
		int sky_baked_to_slot = 2;
		int sky_baked_tile_idx = 0;
		bool sky_baked_needs_full_init = true;
		bool sky_baked_fast_preview = false;

		// 2D World-Space Sky Cloud Shadow Map (R16F) & 3D Height-Sliced CloudVolume3D Shadow Volume (R16F).
		int shadow_map_size = 0;
		int vol_shadow_size = 0;
		int vol_shadow_slices = 0;
		RID shadow_map;
		RID vol_shadow_map;
		CloudShadowParams shadow_params;

		uint32_t frame_index = 0;
		int last_render_mode = -1;
		RID last_cloud_rid;
		uint64_t last_cloud_version = 0;
		Vector3 last_sun_dir = Vector3(0.0f, 0.0f, 0.0f);

		void ensure_volumetric_buffers(const Size2i &p_size);
		void ensure_sky_baked_buffers(int p_size);
		void ensure_shadow_map(int p_size);
		void ensure_vol_shadow_map(int p_size, int p_slices);
		void free_buffers();

		virtual void configure(RenderSceneBuffersRD *p_render_buffers) override {}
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
		float _pad_hp;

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
	};

	mutable RID_Owner<CloudData, true> cloud_owner;
	mutable RID_Owner<CloudVolumeData, true> volume_owner;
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

	VolumetricCloudCompositeShaderRD composite_shader;
	RID composite_shader_version;
	RID composite_pipelines[2]; // 0 = SKY_BAKED, 1 = VOLUMETRIC

	VolumetricCloudShadowShaderRD shadow_shader;
	RID shadow_shader_version;
	RID shadow_pipelines[2]; // 0 = SKY_2D, 1 = VOLUME_3D

	VolumetricCloudSkyOctmapShaderRD sky_octmap_shader;
	RID sky_octmap_shader_version;
	RID sky_octmap_pipeline;

	RID ubo;
	RID volume_ssbo;
	RID linear_repeat_sampler;
	RID linear_clamp_sampler;
	RID linear_clamp_mip_sampler;

	// Lazy procedural noise textures (generated once on first cloud render).
	static constexpr int SHAPE_3D_MIP_LEVELS = 4;
	RID default_shape_3d;
	RID default_shape_3d_mips[SHAPE_3D_MIP_LEVELS];
	RID default_detail_3d;
	RID default_weather_2d;
	bool noises_generated = false;
	bool initialized = false;

	// Decoupled 192x192 triple-buffered 4-frame coherent cloud reflection cache (~0.04 ms/frame).
	// Each 4-frame cycle locks cam_pos/time so tiles never tear, and cross-fades smoothly between slots.
	static constexpr int REFL_OCTMAP_SIZE = 192;
	RID refl_cloud_octmap[3];
	int refl_write_slot = 0;
	int refl_from_slot = 1;
	int refl_to_slot = 2;
	int refl_tile_idx = 0;
	float refl_blend = 1.0f;
	bool refl_needs_full_init = true;
	RID refl_last_cloud_rid;
	uint64_t refl_last_cloud_version = 0;
	Vector3 refl_last_sun_dir = Vector3(0.0f, 0.0f, 0.0f);
	Color refl_last_primary_color = Color(-1.0f, -1.0f, -1.0f);
	float refl_last_primary_energy = -1.0f;
	Vector3 refl_last_secondary_dir = Vector3(0.0f, 0.0f, 0.0f);
	Color refl_last_secondary_color = Color(-1.0f, -1.0f, -1.0f);
	float refl_last_secondary_energy = -1.0f;
	Vector3 refl_cycle_cam_pos;
	double refl_cycle_time = 0.0;
	Vector3 refl_last_cam_pos;
	uint32_t refl_dirty_counter = 0;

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

	static const CloudData &_get_standalone_cloud_data();
	void _ensure_default_noises();
	void _ensure_refl_octmap();
	void _free_volume_baked_textures(CloudVolumeData *p_vd);
	ResolvedCloudTextures _resolve_cloud_textures(const CloudData *p_cd) const;
	void _fill_cloud_common_ubo(VolumetricCloudUBO &r_u, const CloudData *p_cd, const ResolvedCloudTextures &p_tex, double p_time) const;
	void _dispatch_sky_baked(RID p_target_tex, const CloudData *p_cd, const ResolvedCloudTextures &p_tex, RID p_sky_lut_rd, RID p_trans_lut_rd, int p_width, int p_height);
	int _gather_cloud_volumes(const RenderDataRD *p_render_data, double p_time, bool p_for_shadow, bool &r_has_shadow_volumes, LocalVector<AABB> *r_out_aabbs = nullptr, float p_max_shadow_distance = 0.0f, RID *r_custom_ad = nullptr, RID *r_custom_em = nullptr);
	static void _store_matrix(const Projection &p_mat, float *r_out);
	static void _store_transform(const Transform3D &p_xform, float *r_out);

public:
	static VolumetricCloudsRD *get_singleton() { return singleton; }

	void init();
	void cleanup();

	RID allocate_rid();
	void initialize_rid(RID p_rid);
	bool owns_rid(RID p_rid) const { return cloud_owner.owns(p_rid); }
	void free_rid(RID p_rid);
	void set_parameters(RID p_rid, const Dictionary &p_params);
	const CloudData *get_cloud_data(RID p_rid) const { return cloud_owner.get_or_null(p_rid); }

	RID allocate_volume_rid();
	void initialize_volume_rid(RID p_rid);
	bool owns_volume_rid(RID p_rid) const { return volume_owner.owns(p_rid); }
	void free_volume_rid(RID p_rid);
	void set_volume_transform(RID p_rid, const Transform3D &p_transform);
	void set_volume_visible(RID p_rid, bool p_visible);
	void set_volume_parameters(RID p_rid, const Dictionary &p_params);
	void set_active_scenario(RID p_scenario) { active_scenario = p_scenario; }

	bool is_sky_cloud_active(RID p_cloud_rid) const;
	bool is_sky_ibl_active(RID p_cloud_rid) const;
	bool has_visible_cloud_volumes() const;
	bool is_cloud_active(RID p_cloud_rid) const;
	float get_sky_reflection_affect(RID p_cloud_rid) const;
	float get_sky_ambient_affect(RID p_cloud_rid) const;

	struct TransparentOcclusionData {
		bool active = false;
		RID color_tex; // rgb = cloud radiance, a = transmittance T
		RID depth_tex; // r = weighted cloud_dist (m), g = scene_dist (m)
	};

	void render_shadow_map(const RenderDataRD *p_render_data, RID p_cloud_rid, double p_time);
	CloudShadowParams get_shadow_params(const Ref<RenderSceneBuffersRD> &p_render_buffers) const;
	TransparentOcclusionData get_transparent_occlusion_data(const Ref<RenderSceneBuffersRD> &p_render_buffers) const;

	// Amortized 1-tile/frame (4-frame cycle) update of the 192x192 triple-buffered cloud reflection cache.
	// Returns true when SkyRD should refresh its radiance octmap (on cloud/light change, every 2 frames while moving, or every 8 frames on wind drift).
	bool update_reflection_cache(
			RID p_cloud_rid,
			const Vector3 &p_cam_pos,
			double p_time,
			const Vector3 &p_primary_dir,
			const Color &p_primary_color,
			float p_primary_energy,
			const Vector3 &p_secondary_dir,
			const Color &p_secondary_color,
			float p_secondary_energy);

	// Fast 4-tap prefiltered cross-fade composite of the cached 192x192 cloud reflection snapshots onto SkyRD's radiance octmap.
	void composite_to_sky_octmap(
			RID p_octmap_view,
			const Size2i &p_octmap_size,
			float p_border_size_y,
			float p_exposure_scale,
			RID p_cloud_rid,
			float p_cloud_affect = 1.0f,
			float p_hdr_limit_ratio = 0.0f);

	struct RTShadowSettings {
		bool enabled = false;
		bool colored_translucent = false;
		uint32_t max_translucent_bounces = 8;
#ifdef RAYTRACING_ENABLED
		HWRTScene *hwrt_scene = nullptr;
#endif
	};

	void render(const RenderDataRD *p_render_data, RID p_cloud_rid, bool p_flip_y, double p_time, const RTShadowSettings *p_rt_shadows = nullptr);

	VolumetricCloudsRD();
	~VolumetricCloudsRD();
};

} // namespace RendererRD
