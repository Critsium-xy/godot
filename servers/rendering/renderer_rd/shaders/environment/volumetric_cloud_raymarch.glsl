#[compute]

#version 460

#VERSION_DEFINES

#ifdef ENABLE_RT_SHADOWS
#define HWRT_SCENE_SET 1
#include "../effects/hwrt_scene_inc.glsl"
#endif

#include "../area_lights_inc.glsl"
#include "../effects/rt_common_inc.glsl"
#include "../light_data_inc.glsl"
#include "volumetric_cloud_inc.glsl"

#define VC_GI_FLAG_ENV_AMBIENT (1u << 0)
#define VC_GI_FLAG_ENV_SKY_CUBEMAP (1u << 1)
#define VC_GI_FLAG_VOXEL_GI (1u << 2)
#define VC_GI_FLAG_HDDAGI (1u << 3)
#define VC_GI_FLAG_RT_GI (1u << 4)
#define VC_GI_FLAG_RT_SHADOWS (1u << 6)

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 1) uniform restrict writeonly image2D raw_color_out;
layout(rg32f, set = 0, binding = 2) uniform restrict writeonly image2D raw_depth_out;
layout(set = 0, binding = 3) uniform sampler2D depth_tex;
layout(set = 0, binding = 4) uniform sampler2D sky_lut;
layout(set = 0, binding = 5) uniform sampler2D weather_tex;
layout(set = 0, binding = 6) uniform sampler3D shape_tex;
layout(set = 0, binding = 7) uniform sampler3D detail_tex;
layout(set = 0, binding = 8) uniform sampler2D height_profile_1_tex;
layout(set = 0, binding = 9) uniform sampler2D height_profile_2_tex;
layout(set = 0, binding = 10) uniform sampler2D transmittance_lut;
layout(set = 0, binding = 11) uniform sampler2D cloud_shadow_map;
layout(set = 0, binding = 12, std430) readonly buffer CloudVolumeBuffer {
	CloudVolumeGPU data[];
}
cloud_volumes;
layout(set = 0, binding = 13) uniform sampler3D custom_vol_albedo_density[8];
layout(set = 0, binding = 14) uniform sampler3D custom_vol_emission[8];
layout(set = 0, binding = 15) uniform sampler2D directional_shadow_atlas;
layout(set = 0, binding = 16, std140) uniform DirectionalLights {
	DirectionalLightData data[MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS];
}
directional_lights;
layout(set = 0, binding = 17) uniform sampler2D shadow_atlas;
layout(set = 0, binding = 18, std430) restrict readonly buffer OmniLights {
	LightData data[];
}
omni_lights;
layout(set = 0, binding = 19, std430) restrict readonly buffer SpotLights {
	LightData data[];
}
spot_lights;
layout(set = 0, binding = 20, std430) restrict readonly buffer AreaLights {
	LightData data[];
}
area_lights;
layout(set = 0, binding = 21) uniform texture2D area_light_atlas;
layout(set = 0, binding = 22) uniform sampler area_light_sampler;

// Unified GI & Environment IBL bindings (23..30).
#ifdef USE_RADIANCE_OCTMAP_ARRAY
layout(set = 0, binding = 23) uniform texture2DArray env_radiance_octmap;
#else
layout(set = 0, binding = 23) uniform texture2D env_radiance_octmap;
#endif

#define VC_MAX_VOXEL_GI_INSTANCES 8
struct VCVoxelGIData {
	mat4 xform;
	vec3 bounds;
	float dynamic_range;
	float bias;
	float normal_bias;
	bool blend_ambient;
	uint mipmaps;
	vec3 octree_size;
	float exposure_normalization;
};
layout(set = 0, binding = 24, std140) uniform VCVoxelGIs {
	VCVoxelGIData data[VC_MAX_VOXEL_GI_INSTANCES];
}
vc_voxel_gi_instances;
layout(set = 0, binding = 25) uniform texture3D vc_voxel_gi_textures[VC_MAX_VOXEL_GI_INSTANCES];

#define VC_HDDAGI_MAX_CASCADES 8
#define VC_HDDAGI_PROBE_CELLS 8
struct VCHDDAGIProbeCascadeData {
	vec3 position;
	float to_probe;
	ivec3 region_world_offset;
	float to_cell;
	vec3 blend_position;
	float exposure_normalization;
	uvec4 pad2;
};
layout(set = 0, binding = 26, std140) uniform VCHDDAGI {
	ivec3 grid_size;
	int max_cascades;
	float normal_bias;
	float energy;
	float y_mult;
	float reflection_bias;
	ivec3 probe_axis_size;
	uint pad;
	uvec4 pad3;
	VCHDDAGIProbeCascadeData cascades[VC_HDDAGI_MAX_CASCADES];
}
vc_hddagi;
layout(set = 0, binding = 27) uniform texture2DArray vc_hddagi_ambient_texture;
layout(set = 0, binding = 28) uniform texture3D vc_hddagi_occlusion[2];

layout(set = 0, binding = 29) uniform sampler3D vol_gi_atlas_3d;

vec3 vc_sample_vol_gi_atlas(int slot, vec3 lp, vec3 half_size) {
	vec3 uvw = clamp(lp / max(half_size * 2.0, vec3(0.01)) + 0.5, vec3(0.0), vec3(1.0));
	float z_local = clamp(uvw.z, 0.5 / 12.0, 11.5 / 12.0);
	vec3 atlas_uvw = vec3(uvw.x, uvw.y, (float(slot) + z_local) / 32.0);
	return textureLod(vol_gi_atlas_3d, atlas_uvw, 0.0).rgb;
}

vec3 vc_sample_env_radiance_octmap(vec3 world_dir, float roughness_val) {
	vec3 sky_dir = normalize((vc.env_sky_inv_orientation * vec4(world_dir, 0.0)).xyz);
	vec2 oct_uv = rt_dir_to_oct_uv(sky_dir, vc.env_sky_params.x);
	float max_lod = vc.env_sky_params.y;
	float lod = clamp(sqrt(clamp(roughness_val, 0.0, 1.0)) * max_lod, 0.0, max_lod);
#ifdef USE_RADIANCE_OCTMAP_ARRAY
	float layer_lo = floor(lod);
	float layer_hi = min(layer_lo + 1.0, max_lod);
	float frac = lod - layer_lo;
	vec3 a = textureLod(sampler2DArray(env_radiance_octmap, area_light_sampler), vec3(oct_uv, layer_lo), 0.0).rgb;
	vec3 b = textureLod(sampler2DArray(env_radiance_octmap, area_light_sampler), vec3(oct_uv, layer_hi), 0.0).rgb;
	return mix(a, b, frac);
#else
	return textureLod(sampler2D(env_radiance_octmap, area_light_sampler), oct_uv, lod).rgb;
#endif
}

vec3 vc_eval_env_ambient_fallback(vec3 rd) {
	if (!bool(vc.gi_flags & VC_GI_FLAG_ENV_AMBIENT)) {
		return vec3(0.0);
	}
	vec3 amb = vc.env_ambient_color_energy.rgb;
	if (bool(vc.gi_flags & VC_GI_FLAG_ENV_SKY_CUBEMAP)) {
		vec3 s_up = vc_sample_env_radiance_octmap(vec3(0.0, 1.0, 0.0), 0.95);
		vec3 s_hor = vc_sample_env_radiance_octmap(normalize(vec3(rd.x, 0.15, rd.z)), 0.95);
		vec3 s_dn = vc_sample_env_radiance_octmap(vec3(0.0, -1.0, 0.0), 0.95);
		vec3 sky_rad = (s_up * 0.50 + s_hor * 0.35 + s_dn * 0.15) * vc.env_sky_params.z * vc.env_ambient_color_energy.a;
		amb = mix(amb, sky_rad, vc.env_sky_params.w);
	}
	return max(amb, vec3(0.0));
}

vec4 vc_sample_voxel_gi_tex(uint idx, vec3 uvw, float lod) {
	switch (idx) {
		case 0u: return textureLod(sampler3D(vc_voxel_gi_textures[0], area_light_sampler), uvw, lod);
		case 1u: return textureLod(sampler3D(vc_voxel_gi_textures[1], area_light_sampler), uvw, lod);
		case 2u: return textureLod(sampler3D(vc_voxel_gi_textures[2], area_light_sampler), uvw, lod);
		case 3u: return textureLod(sampler3D(vc_voxel_gi_textures[3], area_light_sampler), uvw, lod);
		case 4u: return textureLod(sampler3D(vc_voxel_gi_textures[4], area_light_sampler), uvw, lod);
		case 5u: return textureLod(sampler3D(vc_voxel_gi_textures[5], area_light_sampler), uvw, lod);
		case 6u: return textureLod(sampler3D(vc_voxel_gi_textures[6], area_light_sampler), uvw, lod);
		default: return textureLod(sampler3D(vc_voxel_gi_textures[7], area_light_sampler), uvw, lod);
	}
}

vec3 vc_sample_voxel_gi(vec3 cam_rel_pos, out float out_occ, out bool out_suppress_ambient) {
	out_occ = 0.0;
	out_suppress_ambient = false;
	vec3 total_vgi = vec3(0.0);
	uint vcount = min(vc.voxel_gi_count, uint(VC_MAX_VOXEL_GI_INSTANCES));
	for (uint i = 0u; i < vcount; ++i) {
		vec3 p = (vc_voxel_gi_instances.data[i].xform * vec4(cam_rel_pos, 1.0)).xyz;
		if (all(greaterThanEqual(p, vec3(0.0))) && all(lessThan(p, vc_voxel_gi_instances.data[i].bounds))) {
			p /= max(vc_voxel_gi_instances.data[i].octree_size, vec3(1.0));
			vec4 light = vec4(0.0);
			uint mips = min(vc_voxel_gi_instances.data[i].mipmaps, 8u);
			for (uint j = 0u; j < mips; ++j) {
				vec4 slight = vc_sample_voxel_gi_tex(i, p, float(j));
				light += (1.0 - light.a) * slight;
			}
			total_vgi += light.rgb * vc_voxel_gi_instances.data[i].dynamic_range * vc_voxel_gi_instances.data[i].exposure_normalization;
			out_occ = max(out_occ, clamp(light.a, 0.0, 1.0));
			if (!vc_voxel_gi_instances.data[i].blend_ambient) {
				out_suppress_ambient = true;
			}
		}
	}
	return total_vgi;
}

ivec3 vc_hddagi_modi(ivec3 value, ivec3 p_y) {
	return mix(value % p_y, p_y - ((abs(value) - ivec3(1)) % p_y) - 1, lessThan(sign(value), ivec3(0)));
}

ivec2 vc_hddagi_probe_to_tex(ivec3 local_probe, int p_cascade) {
	ivec3 cell = vc_hddagi_modi(vc_hddagi.cascades[p_cascade].region_world_offset + local_probe, vc_hddagi.probe_axis_size);
	return cell.xy + ivec2(0, cell.z * int(vc_hddagi.probe_axis_size.y));
}

vec3 vc_sample_hddagi(vec3 cam_rel_pos, out bool out_hit_cascade) {
	out_hit_cascade = false;
	int max_c = min(vc_hddagi.max_cascades, VC_HDDAGI_MAX_CASCADES);
	if (max_c <= 0) {
		return vec3(0.0);
	}
	vec3 hpos = vec3(cam_rel_pos.x, cam_rel_pos.y * vc_hddagi.y_mult, cam_rel_pos.z);
	int cascade = VC_HDDAGI_MAX_CASCADES;
	vec3 cascade_pos = vec3(0.0);
	for (int i = 0; i < max_c; ++i) {
		cascade_pos = (hpos - vc_hddagi.cascades[i].position) * vc_hddagi.cascades[i].to_cell;
		if (any(lessThan(cascade_pos, vec3(0.0))) || any(greaterThanEqual(cascade_pos, vec3(vc_hddagi.grid_size)))) {
			continue;
		}
		cascade = i;
		break;
	}
	if (cascade >= VC_HDDAGI_MAX_CASCADES) {
		return vec3(0.0);
	}
	out_hit_cascade = true;

	ivec3 occ_pos = ivec3(cascade_pos);
	vec3 pos_fract = cascade_pos - vec3(occ_pos);
	occ_pos = (occ_pos + vc_hddagi.cascades[cascade].region_world_offset * VC_HDDAGI_PROBE_CELLS) & (vc_hddagi.grid_size - ivec3(1));
	occ_pos.y += (vc_hddagi.grid_size.y + 2) * cascade;
	occ_pos += ivec3(1);
	ivec3 occ_total_size = vc_hddagi.grid_size + ivec3(2);
	occ_total_size.y *= max_c;
	vec3 occ_posf = (vec3(occ_pos) + pos_fract) / vec3(occ_total_size);

	vec4 occ_0 = textureLod(sampler3D(vc_hddagi_occlusion[0], area_light_sampler), occ_posf.yxz, 0.0);
	vec4 occ_1 = textureLod(sampler3D(vc_hddagi_occlusion[1], area_light_sampler), occ_posf.yxz, 0.0);
	float occ_weights[8] = float[](occ_0.x, occ_0.y, occ_0.z, occ_0.w, occ_1.x, occ_1.y, occ_1.z, occ_1.w);

	ivec3 base_probe = ivec3(cascade_pos) / VC_HDDAGI_PROBE_CELLS;
	vec4 ambient_accum = vec4(0.0);
	for (int i = 0; i < 8; ++i) {
		ivec3 probe = base_probe + ((ivec3(i) >> ivec3(0, 1, 2)) & ivec3(1, 1, 1));
		vec3 probe_pos = vec3(probe * VC_HDDAGI_PROBE_CELLS);
		vec3 probe_to_pos = cascade_pos - probe_pos;
		ivec3 probe_occ = (vc_hddagi.cascades[cascade].region_world_offset + probe) & ivec3(1);
		uint weight_index = uint(probe_occ.x) | (uint(probe_occ.y) << 1u) | (uint(probe_occ.z) << 2u);
		vec3 trilinear = clamp(vec3(1.0) - abs(probe_to_pos / float(VC_HDDAGI_PROBE_CELLS)), vec3(0.0), vec3(1.0));
		float weight = max(0.01, occ_weights[weight_index]) * trilinear.x * trilinear.y * trilinear.z;
		ivec2 tex_pos = vc_hddagi_probe_to_tex(probe, cascade);
		vec3 probe_light = texelFetch(sampler2DArray(vc_hddagi_ambient_texture, area_light_sampler), ivec3(tex_pos, cascade), 0).rgb;
		ambient_accum.rgb += probe_light * weight;
		ambient_accum.a += weight;
	}
	if (ambient_accum.a > 1e-5) {
		ambient_accum.rgb /= ambient_accum.a;
	}
	return ambient_accum.rgb * vc_hddagi.cascades[cascade].exposure_normalization * vc_hddagi.energy;
}

vec4 vc_sample_custom_ad(int slot, vec3 uvw) {
	switch (slot) {
		case 0: return textureLod(custom_vol_albedo_density[0], uvw, 0.0);
		case 1: return textureLod(custom_vol_albedo_density[1], uvw, 0.0);
		case 2: return textureLod(custom_vol_albedo_density[2], uvw, 0.0);
		case 3: return textureLod(custom_vol_albedo_density[3], uvw, 0.0);
		case 4: return textureLod(custom_vol_albedo_density[4], uvw, 0.0);
		case 5: return textureLod(custom_vol_albedo_density[5], uvw, 0.0);
		case 6: return textureLod(custom_vol_albedo_density[6], uvw, 0.0);
		default: return textureLod(custom_vol_albedo_density[7], uvw, 0.0);
	}
}

vec3 vc_sample_custom_em(int slot, vec3 uvw) {
	switch (slot) {
		case 0: return textureLod(custom_vol_emission[0], uvw, 0.0).rgb;
		case 1: return textureLod(custom_vol_emission[1], uvw, 0.0).rgb;
		case 2: return textureLod(custom_vol_emission[2], uvw, 0.0).rgb;
		case 3: return textureLod(custom_vol_emission[3], uvw, 0.0).rgb;
		case 4: return textureLod(custom_vol_emission[4], uvw, 0.0).rgb;
		case 5: return textureLod(custom_vol_emission[5], uvw, 0.0).rgb;
		case 6: return textureLod(custom_vol_emission[6], uvw, 0.0).rgb;
		default: return textureLod(custom_vol_emission[7], uvw, 0.0).rgb;
	}
}

struct VolSample {
	float density;
	vec3 tint;
	vec3 emission;
	float absorption;
	float anisotropy;
	float receive_shadow;
	float receive_gi;
	vec3 rt_gi;
	bool has_rt_gi;
	float light_step_base;
};

VolSample vc_sample_cloud_volumes(vec3 world_pos, bool high_detail) {
	int count = min(vc.cloud_volume_count, 32);
	float add_dens = 0.0;
	float sub_dens = 0.0;
	vec3 tint_sum = vec3(0.0);
	vec3 emit_sum = vec3(0.0);
	float abs_sum = 0.0;
	float aniso_sum = 0.0;
	float recv_shadow_sum = 0.0;
	float recv_gi_sum = 0.0;
	float light_step_sum = 0.0;
	vec3 rt_gi_sum = vec3(0.0);
	float rt_gi_w_sum = 0.0;
	bool sample_rt_gi_atlas = high_detail && bool(vc.gi_flags & VC_GI_FLAG_RT_GI);

	for (int i = 0; i < count; ++i) {
		CloudVolumeGPU v = cloud_volumes.data[i];
		vec3 half_size = v.half_size_shape.xyz;
		vec3 lp = vc_vol_to_local_pos(v, world_pos);
		if (any(greaterThan(abs(lp), half_size))) {
			continue;
		}
		float vol_dens = v.density_cov_fade_blend.x;
		float blend_mode = v.density_cov_fade_blend.w;
		int mat_slot = int(round(v.custom_params.x));
		if (mat_slot >= 0 && mat_slot < 8) {
			vec3 uvw = clamp(lp / max(half_size * 2.0, vec3(0.1)) + 0.5, vec3(0.0), vec3(1.0));
			vec4 ad = vc_sample_custom_ad(mat_slot, uvw);
			float d = max(ad.a, 0.0);
			if (blend_mode > 0.5) {
				sub_dens += d * max(vol_dens, 0.05) * 4.0;
				continue;
			}
			if (d <= 0.001) {
				continue;
			}
			float det_ero = v.wind_detail_shadow.z;
			if (high_detail && det_ero > 0.001) {
				float n_scale = max(v.albedo_scale.w, 0.05);
				vec3 wpos = vec3(world_pos.x - v.wind_detail_shadow.x, world_pos.y, world_pos.z - v.wind_detail_shadow.y);
				vec3 det_s = textureLod(detail_tex, wpos / (7.5 * n_scale), 0.0).rgb;
				float det_fbm = det_s.r * 0.625 + det_s.g * 0.25 + det_s.b * 0.125;
				float erosion = (1.0 - det_fbm) * det_ero * mix(0.20, 0.65, 1.0 - clamp(d, 0.0, 1.0));
				d = max(d - erosion, 0.0);
				if (d <= 0.001) {
					continue;
				}
			}
			float contrib = d * max(vol_dens, 0.01) * 4.5;
			add_dens += contrib;
			tint_sum += (ad.rgb * v.albedo_scale.rgb) * contrib;
			abs_sum += max(v.shadow_optical.y, 0.05) * contrib;
			aniso_sum += v.shadow_optical.z * contrib;
			recv_shadow_sum += v.custom_params.y * contrib;
			recv_gi_sum += v.custom_params.z * contrib;
			light_step_sum += clamp(length(half_size) * 0.08, 0.12, 25.0) * contrib;
			if (sample_rt_gi_atlas && v.custom_params.w >= 0.0) {
				int gi_slot = int(round(v.custom_params.w));
				float gw = contrib * v.custom_params.z;
				rt_gi_sum += vc_sample_vol_gi_atlas(gi_slot, lp, half_size) * gw;
				rt_gi_w_sum += gw;
			}
			if (high_detail) {
				vec3 em = vc_sample_custom_em(mat_slot, uvw);
				emit_sum += em * contrib;
				if (v.emission_rgb_energy.w > 0.001) {
					float e_thresh = v.shadow_optical.w;
					float core = smoothstep(e_thresh, min(e_thresh + 0.35, 1.0), clamp(d, 0.0, 1.0));
					emit_sum += v.emission_rgb_energy.rgb * (core * contrib);
				}
			}
			continue;
		}

		float shape_w = vc_vol_shape_weight(lp, half_size, v.half_size_shape.w, v.density_cov_fade_blend.z);
		if (shape_w <= 0.001) {
			continue;
		}
		if (blend_mode > 0.5) {
			sub_dens += shape_w * max(vol_dens, 0.05) * 4.0;
			continue;
		}

		float d = vc_vol_procedural_base_density(world_pos, shape_w, v, shape_tex);
		if (d <= 0.001) {
			continue;
		}

		float det_ero = v.wind_detail_shadow.z;
		if (high_detail && det_ero > 0.001) {
			float n_scale = max(v.albedo_scale.w, 0.05);
			vec3 wpos = vec3(world_pos.x - v.wind_detail_shadow.x, world_pos.y, world_pos.z - v.wind_detail_shadow.y);
			vec3 det_s = textureLod(detail_tex, wpos / (7.5 * n_scale), 0.0).rgb;
			float det_fbm = det_s.r * 0.625 + det_s.g * 0.25 + det_s.b * 0.125;
			float erosion = (1.0 - det_fbm) * det_ero * mix(0.28, 0.82, 1.0 - d);
			d = clamp(vc_remap(d, erosion, 1.0, 0.0, 1.0), 0.0, 1.0);
		}
		d = smoothstep(0.0, 0.55, d);

		float contrib = d * vol_dens * 4.5;
		add_dens += contrib;
		tint_sum += v.albedo_scale.rgb * contrib;
		abs_sum += max(v.shadow_optical.y, 0.05) * contrib;
		aniso_sum += v.shadow_optical.z * contrib;
		recv_shadow_sum += v.custom_params.y * contrib;
		recv_gi_sum += v.custom_params.z * contrib;
		light_step_sum += clamp(length(half_size) * 0.08, 0.12, 25.0) * contrib;
		if (sample_rt_gi_atlas && v.custom_params.w >= 0.0) {
			int gi_slot = int(round(v.custom_params.w));
			float gw = contrib * v.custom_params.z;
			rt_gi_sum += vc_sample_vol_gi_atlas(gi_slot, lp, half_size) * gw;
			rt_gi_w_sum += gw;
		}

		if (high_detail && v.emission_rgb_energy.w > 0.001) {
			float e_thresh = v.shadow_optical.w;
			float core = smoothstep(e_thresh, min(e_thresh + 0.35, 1.0), d * shape_w);
			emit_sum += v.emission_rgb_energy.rgb * (core * contrib);
		}
	}

	VolSample res;
	res.density = max(add_dens - sub_dens, 0.0);
	if (add_dens > 1e-5) {
		float inv_add = 1.0 / add_dens;
		res.tint = tint_sum * inv_add;
		res.absorption = abs_sum * inv_add;
		res.anisotropy = aniso_sum * inv_add;
		res.emission = emit_sum * (res.density * inv_add);
		res.receive_shadow = recv_shadow_sum * inv_add;
		res.receive_gi = recv_gi_sum * inv_add;
		res.has_rt_gi = (rt_gi_w_sum > 1e-5);
		res.rt_gi = res.has_rt_gi ? (rt_gi_sum / rt_gi_w_sum) : vec3(0.0);
		res.light_step_base = light_step_sum * inv_add;
	} else {
		res.tint = vec3(1.0);
		res.absorption = 1.0;
		res.anisotropy = 0.6;
		res.emission = vec3(0.0);
		res.receive_shadow = 1.0;
		res.receive_gi = 1.0;
		res.has_rt_gi = false;
		res.rt_gi = vec3(0.0);
		res.light_step_base = 0.25;
	}
	return res;
}

float vc_sample_cloud_volumes_density_only(vec3 world_pos) {
	VolSample vs = vc_sample_cloud_volumes(world_pos, false);
	return vs.density * vs.absorption;
}

float vc_get_dir_shadow_opacity(float shadow_opacity, uint rt_shadow_index) {
#ifdef ENABLE_RT_SHADOWS
	if (rt_shadow_index != 0xFFFFFFFFu && (rt_shadow_index & 0x80000000u) != 0u) {
		return float(rt_shadow_index & 0xFFFFu) / 65535.0;
	}
#endif
	return shadow_opacity;
}

#ifdef ENABLE_RT_SHADOWS
vec3 vc_trace_rt_shadow(vec3 origin, vec3 dir, float t_max, bool allow_colored, uint max_bounces) {
	if (t_max <= 0.002) {
		return vec3(1.0);
	}
	vec3 transmittance = vec3(1.0);
	uint translucent_hits = 0u;
	uint cull_mask = allow_colored ? HWRT_MASK_ALL_SHADOW : HWRT_MASK_OPAQUE_SHADOW;
	uint ray_flags = allow_colored ? gl_RayFlagsNoneEXT : gl_RayFlagsTerminateOnFirstHitEXT;

	rayQueryEXT rq;
	rayQueryInitializeEXT(rq, hwrt_tlas, ray_flags, cull_mask, origin, 0.002, dir, t_max);

	while (rayQueryProceedEXT(rq)) {
		if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
			uint inst_idx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
			HWRTInstanceData inst = hwrt_instances.data[inst_idx];
			HWRTMaterialData mat = hwrt_materials.data[inst.material_index];

			if (bool(mat.flags & HWRT_MAT_FLAG_ALPHA_SCISSOR)) {
				uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
				vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
				vec4 color_alpha = hwrt_evaluate_albedo_alpha(inst, mat, prim_id, bary);
				if (color_alpha.a >= mat.alpha_scissor_threshold) {
					rayQueryConfirmIntersectionEXT(rq);
					rayQueryTerminateEXT(rq);
				}
				continue;
			}

			if (allow_colored && bool(mat.flags & HWRT_MAT_FLAG_TRANSPARENT)) {
				if (translucent_hits < max_bounces) {
					uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
					vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
					vec4 color_alpha = hwrt_evaluate_albedo_alpha(inst, mat, prim_id, bary);
					float alpha = clamp(color_alpha.a, 0.0, 1.0);
					vec3 tint = clamp(color_alpha.rgb, vec3(0.0), vec3(1.0)) * clamp(mat.uv1_offset_trans.w, 0.0, 1.0);
					transmittance *= mix(vec3(1.0), tint, alpha);
					translucent_hits++;
					if (max(transmittance.r, max(transmittance.g, transmittance.b)) < 0.004) {
						rayQueryConfirmIntersectionEXT(rq);
						rayQueryTerminateEXT(rq);
					}
				}
				continue;
			}

			rayQueryConfirmIntersectionEXT(rq);
			rayQueryTerminateEXT(rq);
		}
	}

	if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
		return vec3(0.0);
	}
	return transmittance;
}
#endif

float vc_sample_directional_shadow(vec3 view_pos, int dl_idx) {
	if (view_pos.z < directional_lights.data[dl_idx].fade_to) {
		return 1.0;
	}
	float depth_z = -view_pos.z;
	vec4 v = vec4(view_pos, 1.0);
	vec4 pssm_coord;
	float z_range;

	if (depth_z < directional_lights.data[dl_idx].shadow_split_offsets.x) {
		pssm_coord = directional_lights.data[dl_idx].shadow_matrix1 * v;
		pssm_coord /= pssm_coord.w;
		z_range = directional_lights.data[dl_idx].shadow_z_range.x;
	} else if (depth_z < directional_lights.data[dl_idx].shadow_split_offsets.y) {
		pssm_coord = directional_lights.data[dl_idx].shadow_matrix2 * v;
		pssm_coord /= pssm_coord.w;
		z_range = directional_lights.data[dl_idx].shadow_z_range.y;
	} else if (depth_z < directional_lights.data[dl_idx].shadow_split_offsets.z) {
		pssm_coord = directional_lights.data[dl_idx].shadow_matrix3 * v;
		pssm_coord /= pssm_coord.w;
		z_range = directional_lights.data[dl_idx].shadow_z_range.z;
	} else {
		pssm_coord = directional_lights.data[dl_idx].shadow_matrix4 * v;
		pssm_coord /= pssm_coord.w;
		z_range = directional_lights.data[dl_idx].shadow_z_range.w;
	}

	if (any(lessThan(pssm_coord.xy, vec2(0.0))) || any(greaterThan(pssm_coord.xy, vec2(1.0)))) {
		return 1.0;
	}

	float depth = textureLod(directional_shadow_atlas, pssm_coord.xy, 0.0).r;
	float shadow = exp(min(0.0, (pssm_coord.z - depth)) * z_range * 10.0);
	shadow = mix(shadow, 1.0, smoothstep(directional_lights.data[dl_idx].fade_from, directional_lights.data[dl_idx].fade_to, view_pos.z));
	return mix(1.0 - directional_lights.data[dl_idx].shadow_opacity, 1.0, shadow);
}

vec3 vc_eval_dir_geo_shadow(vec3 pos, vec3 view_pos, vec3 light_dir, int dl_idx, float recv_shadow) {
	if (dl_idx < 0 || recv_shadow <= 0.001) {
		return vec3(1.0);
	}
	vec3 s_vis = vec3(1.0);
#ifdef ENABLE_RT_SHADOWS
	if (bool(vc.gi_flags & VC_GI_FLAG_RT_SHADOWS) && directional_lights.data[dl_idx].rt_shadow_index != 0xFFFFFFFFu) {
		bool rt_allow_colored = bool(vc.rt_shadow_flags & 1u);
		uint rt_max_bounces = max((vc.rt_shadow_flags >> 8u) & 0xFFu, 1u);
		float dl_op = vc_get_dir_shadow_opacity(directional_lights.data[dl_idx].shadow_opacity, directional_lights.data[dl_idx].rt_shadow_index);
		vec3 rt_vis = vc_trace_rt_shadow(pos, light_dir, 1e6, rt_allow_colored, rt_max_bounces);
		s_vis = mix(vec3(1.0 - dl_op), vec3(1.0), rt_vis);
	} else
#endif
	if (directional_lights.data[dl_idx].shadow_opacity > 0.001) {
		s_vis = vec3(vc_sample_directional_shadow(view_pos, dl_idx));
	}
	return mix(vec3(1.0), s_vis, recv_shadow);
}

// Shared local light self-shadowing + multi-scattering + powder + optional HWRT shadow helper for Omni / Spot / Area lights.
vec3 vc_eval_local_light_scatter(vec3 pos, vec3 rd, vec3 l_dir_world, float d_raw, float light_ds_base, float att, vec3 light_color, float anisotropy, vec3 geo_shadow) {
	vec3 eff_light = max(light_color, vec3(0.0)) * geo_shadow * att;
	float eff_luma = max(eff_light.r, max(eff_light.g, eff_light.b));
	if (eff_luma < 1e-4) {
		return vec3(0.0);
	}

	float p_od = 0.0;
	int local_shadow_steps = clamp(int(vc.local_volume_quality.z), 0, 6);
	if (local_shadow_steps >= 2 && eff_luma > 0.02) {
		// Near-to-far self-shadowing march toward the light (clamped to d_raw so lights outside
		// the volume still capture local smoke billow occlusion instead of sampling empty air).
		float t_start = 0.0;
		float step_scale = 3.0 / float(local_shadow_steps);
		float step_grow = mix(1.85, 1.38, clamp((float(local_shadow_steps) - 3.0) / 3.0, 0.0, 1.0));
		float lstep = min(light_ds_base * step_scale, d_raw * 0.25);
		for (int l = 0; l < local_shadow_steps; ++l) {
			float t_end = min(t_start + lstep, d_raw);
			float seg = t_end - t_start;
			if (seg <= 1e-4) {
				break;
			}
			float t_mid = (t_start + t_end) * 0.5;
			p_od += vc_sample_cloud_volumes_density_only(pos + l_dir_world * t_mid) * seg;
			t_start = t_end;
			lstep *= step_grow;
		}
		p_od *= 1.15;
	} else if (local_shadow_steps >= 1) {
		// Single near-volume tap (when configured to 1 step or low-contribution distant light).
		float tap_d = min(light_ds_base * 1.5, d_raw * 0.45);
		p_od = vc_sample_cloud_volumes_density_only(pos + l_dir_world * tap_d) * min(light_ds_base * 3.0, d_raw * 0.63) * 1.15;
	}

	float cos_t = dot(rd, l_dir_world);
	float phase0 = mix(vc_hg_phase(cos_t, anisotropy), vc_hg_phase(cos_t, -0.25), 0.22);
	float phase1 = mix(vc_hg_phase(cos_t * 0.65, anisotropy), VC_INV_4PI, 0.35);
	float ms = exp(-p_od) * phase0 * 0.62 + exp(-p_od * 0.45) * phase1 * 0.26 + exp(-p_od * 0.20) * VC_INV_4PI * 0.12;
	float powder_mix = 1.0;
	if (local_shadow_steps > 0) {
		float powder = 1.0 - exp(-p_od * 2.2);
		powder_mix = mix(1.0, mix(powder, 1.0, clamp(cos_t * 0.5 + 0.5, 0.0, 1.0)), 0.40);
	}
	return eff_light * (ms * powder_mix * 4.0 * VC_PI);
}

float vc_sample_dual_paraboloid_shadow(vec3 view_pos, mat4 shadow_mat, vec4 uv_rect, vec2 flip_offset, bool use_flip, float shadow_bias, float inv_range, float shadow_opacity) {
	vec3 local_vert = (shadow_mat * vec4(view_pos, 1.0)).xyz;
	float shadow_len = length(local_vert);
	vec3 shadow_sample = local_vert / max(shadow_len, 1e-6);
	if (use_flip && shadow_sample.z >= 0.0) {
		uv_rect.xy += flip_offset;
	}
	shadow_sample.z = 1.0 + abs(shadow_sample.z);
	vec3 spos = vec3(shadow_sample.xy / shadow_sample.z, shadow_len - shadow_bias);
	spos.z = 1.0 - spos.z * inv_range;
	spos.xy = uv_rect.xy + clamp(spos.xy * 0.5 + 0.5, vec2(0.0), vec2(1.0)) * uv_rect.zw;
	float sdepth = textureLod(shadow_atlas, spos.xy, 0.0).r;
	float s = exp(min(0.0, (spos.z - sdepth)) / max(inv_range, 1e-5) * 10.0);
	return mix(1.0 - shadow_opacity, 1.0, s);
}

vec4 vc_march_cloud_volumes(vec3 ro, vec3 rd, float scene_dist, float jitter, out float out_vol_dist) {
	out_vol_dist = scene_dist;
	int count = min(vc.cloud_volume_count, 32);
	if (count <= 0) {
		return vec4(0.0, 0.0, 0.0, 1.0);
	}

	// Collect & merge disjoint ray-box hit spans for ADD volumes so empty air between separated volumes wastes zero steps.
	vec2 spans[8];
	int span_count = 0;
	for (int i = 0; i < count; ++i) {
		CloudVolumeGPU v = cloud_volumes.data[i];
		if (v.density_cov_fade_blend.w > 0.5) {
			continue;
		}
		vec3 lro = vc_vol_to_local_pos(v, ro);
		vec3 lrd = vc_vol_to_local_dir(v, rd);
		float t0, t1;
		if (vc_vol_intersect_box(lro, lrd, v.half_size_shape.xyz, t0, t1)) {
			t0 = max(t0, 0.0);
			t1 = min(t1, scene_dist);
			if (t1 > t0 + 0.01) {
				if (span_count < 8) {
					spans[span_count++] = vec2(t0, t1);
				} else {
					spans[7] = vec2(min(spans[7].x, t0), max(spans[7].y, t1));
				}
			}
		}
	}

	if (span_count == 0) {
		return vec4(0.0, 0.0, 0.0, 1.0);
	}

	for (int i = 1; i < span_count; ++i) {
		vec2 key = spans[i];
		int j = i - 1;
		while (j >= 0 && spans[j].x > key.x) {
			spans[j + 1] = spans[j];
			j--;
		}
		spans[j + 1] = key;
	}
	int merged_count = 1;
	for (int i = 1; i < span_count; ++i) {
		if (spans[i].x <= spans[merged_count - 1].y + 0.5) {
			spans[merged_count - 1].y = max(spans[merged_count - 1].y, spans[i].y);
		} else {
			spans[merged_count++] = spans[i];
		}
	}

	int max_lv_steps = clamp(int(vc.local_volume_quality.x), 8, 128);
	int min_lv_steps = clamp(max_lv_steps / 2, 8, 32);
	float step_density = 0.45 * (float(max_lv_steps) / 32.0);
	int sun_shadow_steps = clamp(int(vc.local_volume_quality.y), 0, 8);
	int total_budget = max_lv_steps * 2;

	// Independent LocalVolume3D optical defaults (decoupled from sky VolumetricCloud parameters).
	const float LV_BACK_ANISO = -0.25;
	const float LV_POWDER_STR = 0.65;
	const float LV_SILVER_STR = 0.55;
	const int LV_OCTAVES = 3;

	vec3 sun_dir = vc.sun_direction;
	vec3 sun_col = vc.sun_color * vc.sun_energy;
	if (vc.transmittance_lut_active > 0.5) {
		sun_col *= vc_sample_transmittance(transmittance_lut, max(ro.y, 10.0), sun_dir.y);
	}
	sun_col *= smoothstep(-0.04, 0.08, sun_dir.y);

	vec3 sec_dir = vc.secondary_light_dir;
	vec3 sec_col = vc.secondary_light_color * vc.secondary_light_energy;
	bool has_sec_light = vc.secondary_light_energy > 0.001 && sec_dir.y > -0.04;
	if (has_sec_light) {
		if (vc.transmittance_lut_active > 0.5) {
			sec_col *= vc_sample_transmittance(transmittance_lut, max(ro.y, 10.0), sec_dir.y);
		}
		sec_col *= smoothstep(-0.04, 0.08, sec_dir.y);
	}
	float sec_cos = has_sec_light ? dot(rd, sec_dir) : 0.0;
	float sec_phase = has_sec_light ? mix(vc_hg_phase(sec_cos, 0.55), vc_hg_phase(sec_cos, LV_BACK_ANISO), 0.28) : 0.0;

	vec3 base_env_amb = vc_eval_env_ambient_fallback(rd);
	bool use_rt_gi = bool(vc.gi_flags & VC_GI_FLAG_RT_GI);
	bool use_hddagi = !use_rt_gi && bool(vc.gi_flags & VC_GI_FLAG_HDDAGI);
	bool use_voxel_gi = !use_rt_gi && bool(vc.gi_flags & VC_GI_FLAG_VOXEL_GI) && vc.voxel_gi_count > 0u;
	float gi_inject = vc.gi_params.x;

	float cos_theta = dot(rd, sun_dir);
	float silver_peak = pow(clamp(cos_theta, 0.0, 1.0), 8.0) * LV_SILVER_STR * 0.65;

	int primary_dl_idx = -1;
	int secondary_dl_idx = -1;
	if (vc.directional_light_count > 0u) {
		uint dl_count = min(vc.directional_light_count, uint(MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS));
		for (uint i = 0u; i < dl_count; ++i) {
			float dl_opacity = vc_get_dir_shadow_opacity(directional_lights.data[i].shadow_opacity, directional_lights.data[i].rt_shadow_index);
			if (dl_opacity <= 0.001) {
				continue;
			}
			vec3 dl_world = normalize(mat3(vc.cam_transform) * directional_lights.data[i].direction);
			if (primary_dl_idx < 0 && dot(dl_world, sun_dir) > 0.995) {
				primary_dl_idx = int(i);
			} else if (has_sec_light && secondary_dl_idx < 0 && dot(dl_world, sec_dir) > 0.995) {
				secondary_dl_idx = int(i);
			}
		}
	}
#ifdef ENABLE_RT_SHADOWS
	bool rt_allow_colored = bool(vc.rt_shadow_flags & 1u);
	uint rt_max_bounces = max((vc.rt_shadow_flags >> 8u) & 0xFFu, 1u);
#endif

	vec3 accum = vec3(0.0);
	float transmittance = 1.0;
	float dist_sum = 0.0;
	float weight_sum = 0.0;
	int steps_used = 0;

	// March each disjoint volume span independently so background volumes never alter foreground ds or self-shadowing,
	// and opaque foreground volumes early-out before ever touching background spans.
	for (int span_idx = 0; span_idx < merged_count; ++span_idx) {
		if (transmittance < 0.015 || steps_used >= total_budget) {
			break;
		}
		float span_t0 = spans[span_idx].x;
		float span_len = spans[span_idx].y - span_t0;
		if (span_len <= 0.01) {
			continue;
		}
		int span_steps = clamp(int(ceil(span_len * step_density)), min_lv_steps, max_lv_steps);
		span_steps = min(span_steps, total_budget - steps_used);
		if (span_steps <= 0) {
			break;
		}
		float ds = span_len / float(span_steps);

		for (int s = 0; s < span_steps; ++s) {
			if (transmittance < 0.015) {
				break;
			}
			steps_used++;
			float t = span_t0 + (float(s) + jitter) * ds;
			vec3 pos = ro + rd * t;
			VolSample vs = vc_sample_cloud_volumes(pos, true);
			float dens = vs.density;
			if (dens <= 1e-4) {
				continue;
			}
			float light_ds_base = vs.light_step_base;

		// Per-volume absorption (scaled by 1.15 baseline to preserve default optical thickness independently of sky clouds).
		float local_abs = vs.absorption * 1.15;
		float local_phase = mix(vc_hg_phase(cos_theta, vs.anisotropy), vc_hg_phase(cos_theta, LV_BACK_ANISO), 0.25);

		float od_light = 0.0;
		if (sun_shadow_steps > 0) {
			float sun_step_scale = (sun_shadow_steps > 4) ? (4.0 / float(sun_shadow_steps)) : 1.0;
			float sun_step_grow = (sun_shadow_steps > 4) ? 1.38 : 1.65;
			float lstep = light_ds_base * sun_step_scale;
			float lt = lstep * 0.5;
			for (int l = 0; l < sun_shadow_steps; ++l) {
				float ld = vc_sample_cloud_volumes_density_only(pos + sun_dir * lt);
				od_light += ld * lstep;
				lt += lstep;
				lstep *= sun_step_grow;
			}
			od_light *= 1.15;
		}

		float ms_scatter = 0.0;
		float a_att = 1.0;
		float b_att = 1.0;
		float c_att = 1.0;
		for (int o = 0; o < LV_OCTAVES; ++o) {
			float b_beer = exp(-od_light * b_att);
			float p_o = mix(vc_hg_phase(cos_theta * c_att, vs.anisotropy), vc_hg_phase(cos_theta * c_att, LV_BACK_ANISO), 0.25);
			float p_term = (o == 0) ? (local_phase + silver_peak) : p_o;
			ms_scatter += a_att * b_beer * p_term;
			a_att *= 0.55;
			b_att *= 0.48;
			c_att *= 0.65;
		}
		float powder_mix = 1.0;
		if (sun_shadow_steps > 0) {
			float powder = 1.0 - exp(-od_light * 2.0);
			powder_mix = mix(1.0, mix(powder, 1.0, clamp(cos_theta * 0.5 + 0.5, 0.0, 1.0)), LV_POWDER_STR);
		}

		vec3 view_pos = (vc.inv_cam_transform * vec4(pos, 1.0)).xyz;
		bool can_recv_shadow = vs.receive_shadow > 0.001 && bool(vc.local_light_counts.w & 2u);
		bool has_shadow_atlas = bool(vc.local_light_counts.w & 1u);

		vec3 sun_geo_shadow = vc_eval_dir_geo_shadow(pos, view_pos, sun_dir, primary_dl_idx, vs.receive_shadow);
		vec3 direct_lit = sun_col * sun_geo_shadow * (ms_scatter * powder_mix * 2.4);

		if (has_sec_light) {
			vec3 sec_geo_shadow = vc_eval_dir_geo_shadow(pos, view_pos, sec_dir, secondary_dl_idx, vs.receive_shadow);
			float sec_od = vc_sample_cloud_volumes_density_only(pos + sec_dir * light_ds_base) * light_ds_base * 2.875;
			float sec_trans = exp(-sec_od) * 0.65 + exp(-sec_od * 0.35) * 0.35;
			direct_lit += sec_col * sec_geo_shadow * (sec_trans * sec_phase * 2.0);
		}

		// Local OmniLight3D illumination + Shadow Atlas (Dual-Paraboloid) / HWRT RT shadows.
		uint o_count = min(vc.local_light_counts.x, 16u);
		for (uint oi = 0u; oi < o_count; ++oi) {
			uint lidx = vc.local_omni_indices[oi >> 2u][oi & 3u];
			vec3 light_rel = omni_lights.data[lidx].position - view_pos;
			float d = length(light_rel);
			float inv_r = omni_lights.data[lidx].inv_radius;
			if (d * inv_r < 1.0 && d > 1e-4) {
				float att = vc_omni_attenuation(d, inv_r, omni_lights.data[lidx].attenuation);
				if (att > 1e-4) {
					vec3 to_l_world = mat3(vc.cam_transform) * light_rel;
					vec3 l_dir_w = to_l_world / d;
					vec3 l_shadow = vec3(1.0);
					if (can_recv_shadow) {
						float l_op = vc_get_dir_shadow_opacity(omni_lights.data[lidx].shadow_opacity, omni_lights.data[lidx].rt_shadow_index);
						if (l_op > 0.001) {
							vec3 s_vis = vec3(1.0);
#ifdef ENABLE_RT_SHADOWS
							if (bool(vc.gi_flags & VC_GI_FLAG_RT_SHADOWS) && omni_lights.data[lidx].rt_shadow_index != 0xFFFFFFFFu) {
								vec3 rt_vis = (d > 0.007) ? vc_trace_rt_shadow(pos, l_dir_w, d - 0.005, rt_allow_colored, rt_max_bounces) : vec3(1.0);
								s_vis = mix(vec3(1.0 - l_op), vec3(1.0), rt_vis);
							} else
#endif
							if (has_shadow_atlas && omni_lights.data[lidx].shadow_opacity > 0.001) {
								s_vis = vec3(vc_sample_dual_paraboloid_shadow(view_pos, omni_lights.data[lidx].shadow_matrix, omni_lights.data[lidx].atlas_rect, omni_lights.data[lidx].direction.xy, true, omni_lights.data[lidx].shadow_bias, inv_r, omni_lights.data[lidx].shadow_opacity));
							}
							l_shadow = mix(vec3(1.0), s_vis, vs.receive_shadow);
						}
					}
					direct_lit += vc_eval_local_light_scatter(pos, rd, l_dir_w, d, light_ds_base, att, omni_lights.data[lidx].color, vs.anisotropy, l_shadow);
				}
			}
		}

		// Local SpotLight3D illumination + Shadow Atlas (Perspective) / HWRT RT shadows.
		uint s_count = min(vc.local_light_counts.y, 8u);
		for (uint si = 0u; si < s_count; ++si) {
			uint lidx = vc.local_spot_indices[si >> 2u][si & 3u];
			vec3 light_rel = spot_lights.data[lidx].position - view_pos;
			float d = length(light_rel);
			float inv_r = spot_lights.data[lidx].inv_radius;
			if (d * inv_r < 1.0 && d > 1e-4) {
				float att = vc_omni_attenuation(d, inv_r, spot_lights.data[lidx].attenuation);
				float cone_angle = spot_lights.data[lidx].cone_angle;
				float scos = max(dot(-light_rel / d, spot_lights.data[lidx].direction), cone_angle);
				float spot_rim = max(0.0001, (1.0 - scos) / max(1.0 - cone_angle, 1e-5));
				att *= 1.0 - pow(spot_rim, spot_lights.data[lidx].cone_attenuation);
				if (att > 1e-4) {
					vec3 to_l_world = mat3(vc.cam_transform) * light_rel;
					vec3 l_dir_w = to_l_world / d;
					vec3 l_shadow = vec3(1.0);
					if (can_recv_shadow) {
						float l_op = vc_get_dir_shadow_opacity(spot_lights.data[lidx].shadow_opacity, spot_lights.data[lidx].rt_shadow_index);
						if (l_op > 0.001) {
							vec3 s_vis = vec3(1.0);
#ifdef ENABLE_RT_SHADOWS
							if (bool(vc.gi_flags & VC_GI_FLAG_RT_SHADOWS) && spot_lights.data[lidx].rt_shadow_index != 0xFFFFFFFFu) {
								vec3 rt_vis = (d > 0.007) ? vc_trace_rt_shadow(pos, l_dir_w, d - 0.005, rt_allow_colored, rt_max_bounces) : vec3(1.0);
								s_vis = mix(vec3(1.0 - l_op), vec3(1.0), rt_vis);
							} else
#endif
							if (has_shadow_atlas && spot_lights.data[lidx].shadow_opacity > 0.001) {
								vec4 splane = spot_lights.data[lidx].shadow_matrix * vec4(view_pos, 1.0);
								if (splane.w > 1e-6) {
									splane.z -= spot_lights.data[lidx].shadow_bias;
									splane /= splane.w;
									if (all(greaterThanEqual(splane.xy, vec2(0.0))) && all(lessThanEqual(splane.xy, vec2(1.0)))) {
										vec3 spos = vec3(splane.xy * spot_lights.data[lidx].atlas_rect.zw + spot_lights.data[lidx].atlas_rect.xy, splane.z);
										float sdepth = textureLod(shadow_atlas, spos.xy, 0.0).r;
										float s = exp(min(0.0, (spos.z - sdepth)) / max(inv_r, 1e-5) * 10.0);
										s_vis = vec3(mix(1.0 - spot_lights.data[lidx].shadow_opacity, 1.0, s));
									}
								}
							}
							l_shadow = mix(vec3(1.0), s_vis, vs.receive_shadow);
						}
					}
					direct_lit += vc_eval_local_light_scatter(pos, rd, l_dir_w, d, light_ds_base, att, spot_lights.data[lidx].color, vs.anisotropy, l_shadow);
				}
			}
		}

		// Local AreaLight3D illumination (LTC polygon + area texture) + Shadow Atlas / HWRT RT shadows.
		uint a_count = min(vc.local_light_counts.z, 8u);
		for (uint ai = 0u; ai < a_count; ++ai) {
			uint lidx = vc.local_area_indices[ai >> 2u][ai & 3u];
			vec3 area_width = area_lights.data[lidx].area_width;
			vec3 area_height = area_lights.data[lidx].area_height;
			vec3 area_dir = area_lights.data[lidx].direction;
			if (dot(area_width, area_width) > 1e-4 && dot(area_height, area_height) > 1e-4) {
				float a_len = length(area_width);
				float b_len = length(area_height);
				vec3 a_norm = area_width / a_len;
				vec3 b_norm = area_height / b_len;
				vec3 light_center = area_lights.data[lidx].position;
				vec3 l_to_v = view_pos - light_center;
				vec3 pos_local = vec3(dot(l_to_v, a_norm), dot(l_to_v, b_norm), dot(l_to_v, -area_dir));
				vec3 closest_local = vec3(clamp(pos_local.x, -a_len * 0.5, a_len * 0.5), clamp(pos_local.y, -b_len * 0.5, b_len * 0.5), 0.0);
				vec3 closest_pt = light_center + closest_local.x * a_norm + closest_local.y * b_norm;
				vec3 light_rel = closest_pt - view_pos;
				float d_raw = length(light_rel);
				vec3 light_vec = (d_raw > 1e-4) ? (light_rel / d_raw) : area_dir;
				float d = max(d_raw, 1.0);
				float inv_center_range = area_lights.data[lidx].cone_attenuation;
				if (d * inv_center_range < 1.0) {
					float att = vc_omni_attenuation(d, area_lights.data[lidx].inv_radius, area_lights.data[lidx].attenuation - 1.0);
					vec3 h_w = area_width * 0.5;
					vec3 h_h = area_height * 0.5;
					vec3 light_points[4] = vec3[](
							light_center - h_w - h_h - view_pos,
							light_center + h_w - h_h - view_pos,
							light_center + h_w + h_h - view_pos,
							light_center - h_w + h_h - view_pos);
					float cutoff = smoothstep(0.0, 0.1, dot(area_dir, l_to_v));
					float ltc_diff = 0.0;
					vec3 tex_col = vec3(1.0);
					ltc_evaluate_diff(light_vec, light_points, area_lights.data[lidx].projector_rect, area_lights.data[lidx].cone_angle, area_light_atlas, area_light_sampler, ltc_diff, tex_col);
					att *= ltc_diff * cutoff;
					if (att > 1e-4) {
						vec3 to_l_world = mat3(vc.cam_transform) * light_rel;
						vec3 l_dir_w = mat3(vc.cam_transform) * light_vec;
						vec3 l_shadow = vec3(1.0);
						if (can_recv_shadow) {
							float l_op = vc_get_dir_shadow_opacity(area_lights.data[lidx].shadow_opacity, area_lights.data[lidx].rt_shadow_index);
							if (l_op > 0.001) {
								vec3 s_vis = vec3(1.0);
#ifdef ENABLE_RT_SHADOWS
								if (bool(vc.gi_flags & VC_GI_FLAG_RT_SHADOWS) && area_lights.data[lidx].rt_shadow_index != 0xFFFFFFFFu) {
									vec3 rt_vis = (d_raw > 0.007) ? vc_trace_rt_shadow(pos, to_l_world / d_raw, d_raw - 0.005, rt_allow_colored, rt_max_bounces) : vec3(1.0);
									s_vis = mix(vec3(1.0 - l_op), vec3(1.0), rt_vis);
								} else
#endif
								if (has_shadow_atlas && area_lights.data[lidx].shadow_opacity > 0.001) {
									s_vis = vec3(vc_sample_dual_paraboloid_shadow(view_pos, area_lights.data[lidx].shadow_matrix, area_lights.data[lidx].atlas_rect, vec2(0.0), false, area_lights.data[lidx].shadow_bias, inv_center_range, area_lights.data[lidx].shadow_opacity));
								}
								l_shadow = mix(vec3(1.0), s_vis, vs.receive_shadow);
							}
						}
						direct_lit += vc_eval_local_light_scatter(pos, rd, l_dir_w, d_raw, light_ds_base, att, area_lights.data[lidx].color * tex_col, vs.anisotropy, l_shadow);
					}
				}
			}
		}

		float sun_shadow_luma = max(sun_geo_shadow.r, max(sun_geo_shadow.g, sun_geo_shadow.b));
		float amb_ao = mix(1.0, exp(-od_light * 0.30), 0.6) * mix(0.75, 1.0, sun_shadow_luma);
		float sigma_t = dens * local_abs;
		float step_T = exp(-sigma_t * ds);
		float w = transmittance * (1.0 - step_T);

		vec3 indirect_gi = base_env_amb;
		float gi_mask = clamp(vs.receive_gi, 0.0, 1.0);
		if (gi_mask > 0.001) {
			vec3 gi_col = base_env_amb;
			if (use_rt_gi && vs.has_rt_gi) {
				gi_col = vs.rt_gi;
			} else if (use_hddagi || use_voxel_gi) {
				vec3 cam_rel_pos = pos - vc.cam_pos;
				if (use_hddagi) {
					bool hit_cascade = false;
					vec3 h_gi = vc_sample_hddagi(cam_rel_pos, hit_cascade);
					if (hit_cascade) {
						gi_col = h_gi * gi_inject;
					}
				}
				if (use_voxel_gi) {
					float v_occ = 0.0;
					bool v_suppress = false;
					vec3 v_gi = vc_sample_voxel_gi(cam_rel_pos, v_occ, v_suppress);
					if (v_suppress) {
						gi_col = v_gi * gi_inject;
					} else if (v_occ > 0.001) {
						gi_col = gi_col * (1.0 - v_occ) + v_gi * gi_inject;
					}
				}
			}
			indirect_gi = mix(base_env_amb, gi_col, gi_mask);
		}
		vec3 scatter_col = (direct_lit + indirect_gi * amb_ao * 0.85) * vs.tint + vs.emission / max(local_abs, 0.05);
		accum += scatter_col * w;
		dist_sum += t * w;
		weight_sum += w;
		transmittance *= step_T;
		}
	}

	if (weight_sum > 1e-4) {
		out_vol_dist = dist_sum / weight_sum;
	}
	transmittance = clamp((transmittance - 0.015) / 0.985, 0.0, 1.0);
	return vec4(accum, transmittance);
}

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (vc.checkerboard_mode > 0u) {
		int parity = int(vc.checkerboard_mode - 1u);
		px.x = px.x * 2 + ((px.y + parity) & 1);
	}
	if (any(greaterThanEqual(px, vc.render_size))) {
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / vec2(vc.render_size);
	vec2 ndc = uv * 2.0 - 1.0;

	vec4 view_far = vc.inv_projection * vec4(ndc, 0.0, 1.0);
	view_far.xyz /= view_far.w;
	vec3 rd = normalize(mat3(vc.cam_transform) * normalize(view_far.xyz));

	float scene_dist = texelFetch(depth_tex, px, 0).r;
	float jitter = vc_temporal_jitter(px, vc.frame_index);
	float cloud_dist = scene_dist;
	vec4 cloud = vec4(0.0, 0.0, 0.0, 1.0);

	if (vc.sky_cloud_active > 0.5) {
		cloud = vc_march_cloud(vc.cam_pos, rd, scene_dist, jitter, true, sky_lut, weather_tex, shape_tex, detail_tex, height_profile_1_tex, height_profile_2_tex, transmittance_lut, cloud_dist);
		if ((vc.god_rays_intensity > 0.001 || vc.god_rays_shadow_darkening > 0.001) && vc.god_rays_density > 0.001 && vc.shadow_map_bounds.z > 0.0) {
			vec4 shafts = vc_march_god_rays(vc.cam_pos, rd, scene_dist, jitter, transmittance_lut, cloud_shadow_map);
			cloud.rgb = cloud.rgb * shafts.a + shafts.rgb;
			cloud.a *= shafts.a;
		}
	}

	if (vc.cloud_volume_count > 0) {
		float vol_dist = scene_dist;
		vec4 vol_cloud = vc_march_cloud_volumes(vc.cam_pos, rd, scene_dist, jitter, vol_dist);
		cloud.rgb = vol_cloud.rgb + cloud.rgb * vol_cloud.a;
		cloud.a *= vol_cloud.a;
		if (vol_cloud.a < 0.995) {
			cloud_dist = min(cloud_dist, vol_dist);
		}
	}

	imageStore(raw_color_out, px, cloud);
	imageStore(raw_depth_out, px, vec4(cloud_dist, scene_dist, 0.0, 0.0));
}
