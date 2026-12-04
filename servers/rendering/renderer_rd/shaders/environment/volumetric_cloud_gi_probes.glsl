#[compute]

#version 460

#VERSION_DEFINES

#ifdef MODE_TRACE_PROBES
#define HWRT_SCENE_SET 1
#include "../effects/hwrt_scene_inc.glsl"
#endif

#include "../effects/rt_common_inc.glsl"
#include "../light_data_inc.glsl"
#include "volumetric_cloud_inc.glsl"

#define VC_GI_FLAG_ENV_AMBIENT (1u << 0)
#define VC_GI_FLAG_ENV_SKY_CUBEMAP (1u << 1)
#define VC_GI_FLAG_RT_GI (1u << 4)
#define VC_GI_FLAG_RT_GI_SHARC (1u << 5)

#define VC_PROBE_RES 12

layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;

struct ProbeJobGPU {
	vec4 l2w_row0; // xyz = basis row 0, w = tx
	vec4 l2w_row1; // xyz = basis row 1, w = ty
	vec4 l2w_row2; // xyz = basis row 2, w = tz
	vec4 half_size_blend; // xyz = half_size, w = history_blend (0 on first frame -> ~0.94 steady)
	uvec4 slot_meta; // x = atlas_slot (0..31), y = frame_seed, z = active_count, w = pad
};

#ifdef MODE_TRACE_PROBES

layout(rgba16f, set = 0, binding = 1) uniform image3D probe_history_atlas;
layout(set = 0, binding = 2, std430) restrict readonly buffer ProbeJobBuffer {
	ProbeJobGPU data[];
}
probe_jobs;
layout(set = 0, binding = 3) uniform sampler2D transmittance_lut;
layout(set = 0, binding = 4, std140) uniform DirectionalLights {
	DirectionalLightData data[MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS];
}
directional_lights;
layout(set = 0, binding = 5, std430) restrict readonly buffer OmniLights {
	LightData data[];
}
omni_lights;
layout(set = 0, binding = 6, std430) restrict readonly buffer SpotLights {
	LightData data[];
}
spot_lights;
layout(set = 0, binding = 7, std430) restrict readonly buffer AreaLights {
	LightData data[];
}
area_lights;
#ifdef USE_RADIANCE_OCTMAP_ARRAY
layout(set = 0, binding = 8) uniform texture2DArray env_radiance_octmap;
#else
layout(set = 0, binding = 8) uniform texture2D env_radiance_octmap;
#endif
layout(set = 0, binding = 9) uniform sampler env_mip_sampler;
layout(set = 0, binding = 10, std430) restrict readonly buffer VCSharcKeysBuffer {
	uint keys[];
}
vc_sharc_keys;
layout(set = 0, binding = 11, std430) restrict readonly buffer VCSharcResolvedBuffer {
	vec4 resolved[];
}
vc_sharc_resolved;

vec3 vc_sample_env_radiance_octmap(vec3 world_dir, float roughness_val) {
	vec3 sky_dir = normalize((vc.env_sky_inv_orientation * vec4(world_dir, 0.0)).xyz);
	vec2 oct_uv = rt_dir_to_oct_uv(sky_dir, vc.env_sky_params.x);
	float max_lod = vc.env_sky_params.y;
	float lod = clamp(sqrt(clamp(roughness_val, 0.0, 1.0)) * max_lod, 0.0, max_lod);
#ifdef USE_RADIANCE_OCTMAP_ARRAY
	float layer_lo = floor(lod);
	float layer_hi = min(layer_lo + 1.0, max_lod);
	float frac = lod - layer_lo;
	vec3 a = textureLod(sampler2DArray(env_radiance_octmap, env_mip_sampler), vec3(oct_uv, layer_lo), 0.0).rgb;
	vec3 b = textureLod(sampler2DArray(env_radiance_octmap, env_mip_sampler), vec3(oct_uv, layer_hi), 0.0).rgb;
	return mix(a, b, frac);
#else
	return textureLod(sampler2D(env_radiance_octmap, env_mip_sampler), oct_uv, lod).rgb;
#endif
}

vec3 vc_eval_env_sky_gi(vec3 world_dir) {
	if (!bool(vc.gi_flags & VC_GI_FLAG_ENV_AMBIENT)) {
		return vec3(0.0);
	}
	vec3 amb = vc.env_ambient_color_energy.rgb;
	if (bool(vc.gi_flags & VC_GI_FLAG_ENV_SKY_CUBEMAP)) {
		vec3 sky_rad = vc_sample_env_radiance_octmap(world_dir, 0.75) * vc.env_sky_params.z * vc.env_ambient_color_energy.a;
		amb = mix(amb, sky_rad, vc.env_sky_params.w);
	}
	return max(amb, vec3(0.0));
}

float vc_get_dir_shadow_opacity(float shadow_opacity, uint rt_shadow_index) {
	if (rt_shadow_index != 0xFFFFFFFFu && (rt_shadow_index & 0x80000000u) != 0u) {
		return float(rt_shadow_index & 0xFFFFu) / 65535.0;
	}
	return shadow_opacity;
}

bool vc_sharc_query(vec3 world_pos, vec3 world_normal, out vec3 out_irrad) {
	uint level = sharc_compute_level(world_pos, vc.cam_pos, vc.gi_params.z);
	uint nface = sharc_quantize_normal(world_normal);
	uint base_slot, checksum;
	sharc_compute_level_hash(world_pos, nface, level, vc.gi_params.z, base_slot, checksum);
	for (uint p = 0u; p < SHARC_MAX_PROBES; ++p) {
		uint slot = (base_slot + p) & SHARC_MASK;
		if (vc_sharc_keys.keys[slot] == checksum) {
			vec4 val = vc_sharc_resolved.resolved[slot];
			if (val.a > 0.5) {
				out_irrad = val.rgb;
				return true;
			}
			out_irrad = vec3(0.0);
			return false;
		}
	}
	out_irrad = vec3(0.0);
	return false;
}

float vc_trace_rtgi_shadow(vec3 origin, vec3 dir, float max_t) {
	if (max_t <= 0.004) {
		return 1.0;
	}
	rayQueryEXT sq;
	rayQueryInitializeEXT(sq, hwrt_tlas, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, HWRT_MASK_OPAQUE_SHADOW, origin, 0.004, dir, max_t);
	while (rayQueryProceedEXT(sq)) {
	}
	return (rayQueryGetIntersectionTypeEXT(sq, true) == gl_RayQueryCommittedIntersectionNoneEXT) ? 1.0 : 0.0;
}

vec3 vc_eval_rtgi_hit_direct(vec3 hit_pos, vec3 hit_normal, vec3 sun_dir, vec3 sun_col, float sun_shadow_op, bool has_sec, vec3 sec_dir, vec3 sec_col, float sec_shadow_op) {
	vec3 origin = hit_pos + hit_normal * 0.015;
	vec3 total = vec3(0.0);

	float sun_ndl = max(dot(hit_normal, sun_dir), 0.0);
	if (sun_ndl > 1e-4 && max(sun_col.r, max(sun_col.g, sun_col.b)) > 1e-4) {
		float vis = (sun_shadow_op > 0.001) ? mix(1.0 - sun_shadow_op, 1.0, vc_trace_rtgi_shadow(origin, sun_dir, vc.gi_params.w)) : 1.0;
		total += (sun_col * vc.rt_gi_dir_inv_pi) * (sun_ndl * vis);
	}
	if (has_sec) {
		float sec_ndl = max(dot(hit_normal, sec_dir), 0.0);
		if (sec_ndl > 1e-4) {
			float vis = (sec_shadow_op > 0.001) ? mix(1.0 - sec_shadow_op, 1.0, vc_trace_rtgi_shadow(origin, sec_dir, vc.gi_params.w)) : 1.0;
			total += (sec_col * vc.rt_gi_dir_inv_pi) * (sec_ndl * vis);
		}
	}

	vec3 hit_view = (vc.inv_cam_transform * vec4(hit_pos, 1.0)).xyz;
	uint o_count = min(vc.local_light_counts.x, 16u);
	for (uint oi = 0u; oi < o_count; ++oi) {
		uint lidx = vc.local_omni_indices[oi >> 2u][oi & 3u];
		vec3 light_rel = omni_lights.data[lidx].position - hit_view;
		float d = length(light_rel);
		float inv_r = omni_lights.data[lidx].inv_radius;
		if (d * inv_r < 1.0 && d > 1e-4) {
			vec3 l_dir_w = normalize(mat3(vc.cam_transform) * light_rel);
			float ndl = max(dot(hit_normal, l_dir_w), 0.0);
			if (ndl > 1e-4) {
				float att = vc_omni_attenuation(d, inv_r, omni_lights.data[lidx].attenuation);
				if (att > 1e-4) {
					float l_op = vc_get_dir_shadow_opacity(omni_lights.data[lidx].shadow_opacity, omni_lights.data[lidx].rt_shadow_index);
					float vis = (l_op > 0.001) ? mix(1.0 - l_op, 1.0, vc_trace_rtgi_shadow(origin, l_dir_w, d - 0.01)) : 1.0;
					total += (max(omni_lights.data[lidx].color, vec3(0.0)) * VC_INV_PI) * (att * ndl * vis);
				}
			}
		}
	}

	uint s_count = min(vc.local_light_counts.y, 8u);
	for (uint si = 0u; si < s_count; ++si) {
		uint lidx = vc.local_spot_indices[si >> 2u][si & 3u];
		vec3 light_rel = spot_lights.data[lidx].position - hit_view;
		float d = length(light_rel);
		float inv_r = spot_lights.data[lidx].inv_radius;
		if (d * inv_r < 1.0 && d > 1e-4) {
			vec3 l_dir_w = normalize(mat3(vc.cam_transform) * light_rel);
			float ndl = max(dot(hit_normal, l_dir_w), 0.0);
			if (ndl > 1e-4) {
				float att = vc_omni_attenuation(d, inv_r, spot_lights.data[lidx].attenuation);
				float cone_angle = spot_lights.data[lidx].cone_angle;
				float scos = max(dot(-light_rel / d, spot_lights.data[lidx].direction), cone_angle);
				float spot_rim = max(0.0001, (1.0 - scos) / max(1.0 - cone_angle, 1e-5));
				att *= 1.0 - pow(spot_rim, spot_lights.data[lidx].cone_attenuation);
				if (att > 1e-4) {
					float l_op = vc_get_dir_shadow_opacity(spot_lights.data[lidx].shadow_opacity, spot_lights.data[lidx].rt_shadow_index);
					float vis = (l_op > 0.001) ? mix(1.0 - l_op, 1.0, vc_trace_rtgi_shadow(origin, l_dir_w, d - 0.01)) : 1.0;
					total += (max(spot_lights.data[lidx].color, vec3(0.0)) * VC_INV_PI) * (att * ndl * vis);
				}
			}
		}
	}

	uint a_count = min(vc.local_light_counts.z, 8u);
	for (uint ai = 0u; ai < a_count; ++ai) {
		uint lidx = vc.local_area_indices[ai >> 2u][ai & 3u];
		vec3 light_rel = area_lights.data[lidx].position - hit_view;
		float d = length(light_rel);
		float inv_r = area_lights.data[lidx].cone_attenuation;
		if (d * inv_r < 1.0 && d > 1e-4) {
			float front = dot(area_lights.data[lidx].direction, -light_rel / d);
			if (front > 0.0) {
				vec3 l_dir_w = normalize(mat3(vc.cam_transform) * light_rel);
				float ndl = max(dot(hit_normal, l_dir_w), 0.0);
				if (ndl > 1e-4) {
					float att = vc_omni_attenuation(max(d, 0.5), area_lights.data[lidx].inv_radius, area_lights.data[lidx].attenuation) * front;
					if (att > 1e-4) {
						float l_op = vc_get_dir_shadow_opacity(area_lights.data[lidx].shadow_opacity, area_lights.data[lidx].rt_shadow_index);
						float vis = (l_op > 0.001) ? mix(1.0 - l_op, 1.0, vc_trace_rtgi_shadow(origin, l_dir_w, d - 0.01)) : 1.0;
						total += (max(area_lights.data[lidx].color, vec3(0.0)) * VC_INV_PI) * (att * ndl * vis);
					}
				}
			}
		}
	}

	return total;
}

void main() {
	ivec3 gid = ivec3(gl_GlobalInvocationID.xyz);
	int job_idx = gid.z / VC_PROBE_RES;
	int lz = gid.z - job_idx * VC_PROBE_RES;
	if (gid.x >= VC_PROBE_RES || gid.y >= VC_PROBE_RES || job_idx >= int(probe_jobs.data[0].slot_meta.z)) {
		return;
	}

	ProbeJobGPU job = probe_jobs.data[job_idx];

	vec3 half_size = job.half_size_blend.xyz;
	float history_blend = job.half_size_blend.w;
	int atlas_slot = int(job.slot_meta.x);
	uint frame_seed = job.slot_meta.y;

	// Sub-cell temporal jitter avoids probes permanently sitting on thin wall surfaces.
	uint rng = pcg_hash(uint(gid.x) * 1973u + uint(gid.y) * 9277u + uint(lz) * 26699u + uint(atlas_slot) * 104729u + frame_seed * 49979u);
	vec3 j;
	rng = pcg_hash(rng);
	j.x = float(rng >> 8u) * (1.0 / 16777216.0) - 0.5;
	rng = pcg_hash(rng);
	j.y = float(rng >> 8u) * (1.0 / 16777216.0) - 0.5;
	rng = pcg_hash(rng);
	j.z = float(rng >> 8u) * (1.0 / 16777216.0) - 0.5;

	vec3 uvw = (vec3(gid.x, gid.y, lz) + 0.5 + j * 0.45) / float(VC_PROBE_RES);
	vec3 local_pos = (clamp(uvw, vec3(0.0), vec3(1.0)) * 2.0 - 1.0) * half_size;
	vec3 world_pos = vec3(
			dot(job.l2w_row0.xyz, local_pos) + job.l2w_row0.w,
			dot(job.l2w_row1.xyz, local_pos) + job.l2w_row1.w,
			dot(job.l2w_row2.xyz, local_pos) + job.l2w_row2.w);

	vec3 sun_dir = vc.sun_direction;
	vec3 sun_col = vc.sun_color * vc.sun_energy;
	if (vc.transmittance_lut_active > 0.5) {
		sun_col *= vc_sample_transmittance(transmittance_lut, max(world_pos.y, 10.0), sun_dir.y);
	}
	sun_col *= smoothstep(-0.04, 0.08, sun_dir.y);

	vec3 sec_dir = vc.secondary_light_dir;
	vec3 sec_col = vc.secondary_light_color * vc.secondary_light_energy;
	bool has_sec_light = vc.secondary_light_energy > 0.001 && sec_dir.y > -0.04;
	if (has_sec_light) {
		if (vc.transmittance_lut_active > 0.5) {
			sec_col *= vc_sample_transmittance(transmittance_lut, max(world_pos.y, 10.0), sec_dir.y);
		}
		sec_col *= smoothstep(-0.04, 0.08, sec_dir.y);
	}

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
	float sun_shadow_op = (vc.directional_light_count > 0u)
			? ((primary_dl_idx >= 0) ? vc_get_dir_shadow_opacity(directional_lights.data[primary_dl_idx].shadow_opacity, directional_lights.data[primary_dl_idx].rt_shadow_index) : 0.0)
			: 1.0;
	float sec_shadow_op = (vc.directional_light_count > 0u)
			? ((secondary_dl_idx >= 0) ? vc_get_dir_shadow_opacity(directional_lights.data[secondary_dl_idx].shadow_opacity, directional_lights.data[secondary_dl_idx].rt_shadow_index) : 0.0)
			: 1.0;

	float max_d = max(vc.gi_params.w, 1.0);
	bool use_sharc = bool(vc.gi_flags & VC_GI_FLAG_RT_GI_SHARC);
	float bounce_e = min(vc.gi_params.y, 0.95);

	// 4 stratified spherical rays covering all 4 azimuth quadrants; flip hemisphere parity per frame to cover all 8 octants.
	vec3 gi_sum = vec3(0.0);
	ivec2 sobol_px = ivec2(gid.x + lz * VC_PROBE_RES, gid.y + atlas_slot * VC_PROBE_RES);
	for (uint r = 0u; r < 4u; ++r) {
		vec2 u = sample_sobol_2d(sobol_px, r, 4u, frame_seed + 53u);
		float cos_theta = (((r ^ frame_seed) & 1u) == 0u) ? u.x : -u.x;
		float sin_theta = sqrt(max(1.0 - cos_theta * cos_theta, 0.0));
		float phi = (float(r) + u.y) * (M_TAU * 0.25);
		vec3 ray_dir = normalize(vec3(sin_theta * cos(phi), cos_theta, sin_theta * sin(phi)));

		rayQueryEXT rq;
		rayQueryInitializeEXT(rq, hwrt_tlas, gl_RayFlagsNoneEXT, HWRT_MASK_OPAQUE_REFLECTION, world_pos, 0.01, ray_dir, max_d);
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
					}
					continue;
				}
				rayQueryConfirmIntersectionEXT(rq);
			}
		}

		vec3 rad;
		if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
			rad = vc_eval_env_sky_gi(ray_dir);
		} else {
			float t_hit = rayQueryGetIntersectionTEXT(rq, true);
			vec3 hit_pos = world_pos + ray_dir * t_hit;
			uint inst_idx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
			uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(rq, true);
			vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, true);
			mat4x3 w2o = rayQueryGetIntersectionWorldToObjectEXT(rq, true);

			HWRTInstanceData inst = hwrt_instances.data[inst_idx];
			HWRTMaterialData mat = hwrt_materials.data[inst.material_index];
			uvec3 tri = hwrt_fetch_triangle_indices(inst, prim_id);
			vec3 hit_n = hwrt_fetch_triangle_world_normal(inst, tri, w2o, ray_dir);

			vec4 albedo_rgba;
			vec3 emission_rgb;
			float roughness;
			float metallic;
			hwrt_evaluate_surface_material(inst, mat, tri, bary, albedo_rgba, emission_rgb, roughness, metallic);

			vec3 em = max(emission_rgb, vec3(0.0)) * vc.exposure_scale;
			if (bool(mat.flags & HWRT_MAT_FLAG_UNSHADED)) {
				rad = clamp(albedo_rgba.rgb, vec3(0.0), vec3(1.0)) + em;
			} else {
				vec3 direct = vc_eval_rtgi_hit_direct(hit_pos, hit_n, sun_dir, sun_col, sun_shadow_op, has_sec_light, sec_dir, sec_col, sec_shadow_op);
				vec3 cached = vec3(0.0);
				if (use_sharc) {
					vc_sharc_query(hit_pos, hit_n, cached);
				}
				vec3 diff = min(clamp(albedo_rgba.rgb, vec3(0.0), vec3(1.0)) * (1.0 - metallic), vec3(0.85));
				rad = em + diff * (direct + bounce_e * cached);
			}
		}
		gi_sum += clamp(rad, vec3(0.0), vec3(12.0)) * 0.25;
	}

	vec3 new_irrad = gi_sum * vc.rt_gi_energy * vc.gi_params.x;
	ivec3 atlas_coord = ivec3(gid.x, gid.y, atlas_slot * VC_PROBE_RES + lz);
	vec3 accum = new_irrad;
	if (history_blend > 0.001) {
		vec3 prev = imageLoad(probe_history_atlas, atlas_coord).rgb;
		accum = mix(new_irrad, prev, history_blend);
	}
	imageStore(probe_history_atlas, atlas_coord, vec4(accum, 1.0));
}

#else

// MODE_SMOOTH_PROBES: 3x3x3 Gaussian spatial filter within each volume's 12x12x12 probe slot.
layout(set = 0, binding = 1) uniform sampler3D probe_history_atlas_tex;
layout(set = 0, binding = 2, std430) restrict readonly buffer ProbeJobBuffer {
	ProbeJobGPU data[];
}
probe_jobs;
layout(rgba16f, set = 0, binding = 3) uniform restrict writeonly image3D probe_filtered_atlas_out;

void main() {
	ivec3 gid = ivec3(gl_GlobalInvocationID.xyz);
	int job_idx = gid.z / VC_PROBE_RES;
	int lz = gid.z - job_idx * VC_PROBE_RES;
	if (gid.x >= VC_PROBE_RES || gid.y >= VC_PROBE_RES || job_idx >= int(probe_jobs.data[0].slot_meta.z)) {
		return;
	}

	ProbeJobGPU job = probe_jobs.data[job_idx];

	int atlas_slot = int(job.slot_meta.x);
	int z_base = atlas_slot * VC_PROBE_RES;

	const float K[3] = float[](0.25, 0.5, 0.25);
	vec3 sum = vec3(0.0);
	for (int dz = -1; dz <= 1; ++dz) {
		int nz = z_base + clamp(lz + dz, 0, VC_PROBE_RES - 1);
		float wz = K[dz + 1];
		for (int dy = -1; dy <= 1; ++dy) {
			int ny = clamp(gid.y + dy, 0, VC_PROBE_RES - 1);
			float wyz = wz * K[dy + 1];
			for (int dx = -1; dx <= 1; ++dx) {
				int nx = clamp(gid.x + dx, 0, VC_PROBE_RES - 1);
				sum += texelFetch(probe_history_atlas_tex, ivec3(nx, ny, nz), 0).rgb * (wyz * K[dx + 1]);
			}
		}
	}

	imageStore(probe_filtered_atlas_out, ivec3(gid.x, gid.y, z_base + lz), vec4(sum, 1.0));
}

#endif
