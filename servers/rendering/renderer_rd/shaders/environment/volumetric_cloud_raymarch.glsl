#[compute]

#version 460

#VERSION_DEFINES

#ifdef ENABLE_RT_SHADOWS
#define HWRT_SCENE_SET 1
#include "../effects/hwrt_scene_inc.glsl"
#endif

#include "../area_lights_inc.glsl"
#include "../light_data_inc.glsl"
#include "volumetric_cloud_inc.glsl"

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

vec4 vc_sample_custom_ad(int slot, vec3 uvw) {
	if (slot == 0) {
		return textureLod(custom_vol_albedo_density[0], uvw, 0.0);
	} else if (slot == 1) {
		return textureLod(custom_vol_albedo_density[1], uvw, 0.0);
	} else if (slot == 2) {
		return textureLod(custom_vol_albedo_density[2], uvw, 0.0);
	} else if (slot == 3) {
		return textureLod(custom_vol_albedo_density[3], uvw, 0.0);
	} else if (slot == 4) {
		return textureLod(custom_vol_albedo_density[4], uvw, 0.0);
	} else if (slot == 5) {
		return textureLod(custom_vol_albedo_density[5], uvw, 0.0);
	} else if (slot == 6) {
		return textureLod(custom_vol_albedo_density[6], uvw, 0.0);
	}
	return textureLod(custom_vol_albedo_density[7], uvw, 0.0);
}

vec3 vc_sample_custom_em(int slot, vec3 uvw) {
	if (slot == 0) {
		return textureLod(custom_vol_emission[0], uvw, 0.0).rgb;
	} else if (slot == 1) {
		return textureLod(custom_vol_emission[1], uvw, 0.0).rgb;
	} else if (slot == 2) {
		return textureLod(custom_vol_emission[2], uvw, 0.0).rgb;
	} else if (slot == 3) {
		return textureLod(custom_vol_emission[3], uvw, 0.0).rgb;
	} else if (slot == 4) {
		return textureLod(custom_vol_emission[4], uvw, 0.0).rgb;
	} else if (slot == 5) {
		return textureLod(custom_vol_emission[5], uvw, 0.0).rgb;
	} else if (slot == 6) {
		return textureLod(custom_vol_emission[6], uvw, 0.0).rgb;
	}
	return textureLod(custom_vol_emission[7], uvw, 0.0).rgb;
}

struct VolSample {
	float density;
	vec3 tint;
	vec3 emission;
	float absorption;
	float anisotropy;
	float receive_shadow;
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
			// Baked FogMaterial / shader_type fog local 3D field.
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
			// SUBTRACT: carve smooth hole in overlapping volumes.
			sub_dens += shape_w * max(vol_dens, 0.05) * 4.0;
			continue;
		}

		float cov = v.density_cov_fade_blend.y;
		float n_scale = max(v.albedo_scale.w, 0.05);
		vec3 wpos = vec3(world_pos.x - v.wind_detail_shadow.x, world_pos.y, world_pos.z - v.wind_detail_shadow.y);
		vec3 shape_uv = wpos / (24.0 * n_scale);
		vec4 shape_s = textureLod(shape_tex, shape_uv, 0.0);
		float low_fbm = shape_s.g * 0.625 + shape_s.b * 0.25 + shape_s.a * 0.125;
		float base_c = vc_remap(shape_s.r, -(1.0 - low_fbm) * 0.85, 1.0, 0.0, 1.0);
		base_c *= shape_w;

		float d = clamp(vc_remap(base_c, 1.0 - cov, 1.0, 0.0, 1.0), 0.0, 1.0);
		if (d <= 0.001) {
			continue;
		}

		float det_ero = v.wind_detail_shadow.z;
		if (high_detail && det_ero > 0.001) {
			vec3 det_uv = wpos / (7.5 * n_scale);
			vec3 det_s = textureLod(detail_tex, det_uv, 0.0).rgb;
			float det_fbm = det_s.r * 0.625 + det_s.g * 0.25 + det_s.b * 0.125;
			float erosion = (1.0 - det_fbm) * det_ero * mix(0.28, 0.82, 1.0 - d);
			d = clamp(vc_remap(d, erosion, 1.0, 0.0, 1.0), 0.0, 1.0);
		}
		// Crisp cumulus billow shaping so local volumes look like sculpted clouds/smoke instead of soft mist.
		d = smoothstep(0.0, 0.55, d);

		float contrib = d * vol_dens * 4.5;
		add_dens += contrib;
		tint_sum += v.albedo_scale.rgb * contrib;
		abs_sum += max(v.shadow_optical.y, 0.05) * contrib;
		aniso_sum += v.shadow_optical.z * contrib;
		recv_shadow_sum += v.custom_params.y * contrib;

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
	} else {
		res.tint = vec3(1.0);
		res.absorption = 1.0;
		res.anisotropy = 0.6;
		res.emission = vec3(0.0);
		res.receive_shadow = 1.0;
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
			continue; // Skip SUBTRACT volumes for bounding span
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

	// Insertion-sort spans by t0 and merge overlapping intervals.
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

	float total_len = 0.0;
	for (int i = 0; i < merged_count; ++i) {
		total_len += spans[i].y - spans[i].x;
	}
	if (total_len <= 0.01) {
		return vec4(0.0, 0.0, 0.0, 1.0);
	}

	int total_steps = clamp(int(ceil(total_len * 0.45)), 16, 32);
	float ds = total_len / float(total_steps);
	float light_ds_base = clamp(total_len * 0.055, 0.5, 25.0);

	// Primary sun/moon light with atmospheric transmittance tint.
	vec3 sun_dir = vc.sun_direction;
	vec3 sun_col = vc.sun_color * vc.sun_energy;
	if (vc.transmittance_lut_active > 0.5) {
		sun_col *= vc_sample_transmittance(transmittance_lut, max(ro.y, 10.0), sun_dir.y);
	}
	float sun_elev = smoothstep(-0.04, 0.08, sun_dir.y);
	sun_col *= sun_elev;

	// Optional secondary directional light (e.g., Moon).
	vec3 sec_dir = vc.secondary_light_dir;
	vec3 sec_col = vc.secondary_light_color * vc.secondary_light_energy;
	bool has_sec_light = vc.secondary_light_energy > 0.001 && sec_dir.y > -0.04;
	if (has_sec_light) {
		if (vc.transmittance_lut_active > 0.5) {
			sec_col *= vc_sample_transmittance(transmittance_lut, max(ro.y, 10.0), sec_dir.y);
		}
		sec_col *= smoothstep(-0.04, 0.08, sec_dir.y);
	}
	float sec_phase = has_sec_light ? vc_dual_lobe_phase(dot(rd, sec_dir)) : 0.0;

	// Sky ambient irradiance.
	vec3 sky_amb = vc.ambient_color;
	if (vc.sky_lut_active > 0.5) {
		vec3 sky_up = vc_sample_sky_lut(sky_lut, vec3(0.0, 1.0, 0.0));
		vec3 sky_hor = vc_sample_sky_lut(sky_lut, normalize(vec3(rd.x, 0.15, rd.z)));
		sky_amb = mix(sky_amb, (sky_up * 0.55 + sky_hor * 0.45) * 0.9, vc.ambient_sky_affect);
	}

	float cos_theta = dot(rd, sun_dir);
	float phase = vc_dual_lobe_phase(cos_theta);
	float silver_peak = pow(clamp(cos_theta, 0.0, 1.0), 8.0) * vc.silver_lining_intensity * 0.65;
	int octaves = clamp(vc.multi_scatter_octaves, 1, 4);

	// Match primary/secondary directional lights to Godot's PSSM / RT DirectionalLights buffer once per pixel.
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

	for (int s = 0; s < total_steps; ++s) {
		if (transmittance < 0.015) {
			break;
		}
		// Map uniform active-length coordinate onto the merged disjoint volume spans.
		float u_dist = (float(s) + jitter) * ds;
		float t = spans[merged_count - 1].y;
		float rem = u_dist;
		for (int si = 0; si < merged_count; ++si) {
			float slen = spans[si].y - spans[si].x;
			if (rem <= slen || si == merged_count - 1) {
				t = spans[si].x + min(rem, slen);
				break;
			}
			rem -= slen;
		}
		vec3 pos = ro + rd * t;
		VolSample vs = vc_sample_cloud_volumes(pos, true);
		float dens = vs.density;
		if (dens <= 1e-4) {
			continue;
		}

		float local_abs = vc.light_absorption * vs.absorption;
		float local_phase = mix(vc_hg_phase(cos_theta, vs.anisotropy), vc_hg_phase(cos_theta, vc.back_anisotropy), 0.25);

		// 4-step lightweight self-shadow march along sun_dir (weighted by per-volume absorption).
		float od_light = 0.0;
		float lt = light_ds_base * 0.5;
		float lstep = light_ds_base;
		for (int l = 0; l < 4; ++l) {
			float ld = vc_sample_cloud_volumes_density_only(pos + sun_dir * lt);
			od_light += ld * lstep;
			lt += lstep;
			lstep *= 1.65;
		}

		// Multi-scattering Beer-Lambert + Beer-Powder.
		float ms_scatter = 0.0;
		float a_att = 1.0;
		float b_att = 1.0;
		float c_att = 1.0;
		for (int o = 0; o < octaves; ++o) {
			float b_beer = exp(-od_light * vc.light_absorption * b_att);
			float p_o = mix(vc_hg_phase(cos_theta * c_att, vs.anisotropy), vc_hg_phase(cos_theta * c_att, vc.back_anisotropy), 0.25);
			float p_term = mix(p_o, local_phase + silver_peak, (o == 0) ? 1.0 : 0.0);
			ms_scatter += a_att * b_beer * p_term;
			a_att *= 0.55;
			b_att *= 0.48;
			c_att *= 0.65;
		}
		float powder = 1.0 - exp(-od_light * 2.0 * vc.light_absorption);
		float powder_mix = mix(1.0, mix(powder, 1.0, clamp(cos_theta * 0.5 + 0.5, 0.0, 1.0)), vc.powder_strength);

		vec3 view_pos = (vc.inv_cam_transform * vec4(pos, 1.0)).xyz;
		bool can_recv_shadow = vs.receive_shadow > 0.001 && bool(vc.local_light_counts.w & 2u);
		bool has_shadow_atlas = bool(vc.local_light_counts.w & 1u);

		vec3 sun_geo_shadow = vec3(1.0);
		vec3 sec_geo_shadow = vec3(1.0);
		if (vs.receive_shadow > 0.001 && (primary_dl_idx >= 0 || secondary_dl_idx >= 0)) {
			if (primary_dl_idx >= 0) {
				vec3 s_vis = vec3(1.0);
#ifdef ENABLE_RT_SHADOWS
				if (directional_lights.data[primary_dl_idx].rt_shadow_index != 0xFFFFFFFFu) {
					float dl_op = vc_get_dir_shadow_opacity(directional_lights.data[primary_dl_idx].shadow_opacity, directional_lights.data[primary_dl_idx].rt_shadow_index);
					vec3 rt_vis = vc_trace_rt_shadow(pos, sun_dir, 1e6, rt_allow_colored, rt_max_bounces);
					s_vis = mix(vec3(1.0 - dl_op), vec3(1.0), rt_vis);
				} else
#endif
				if (directional_lights.data[primary_dl_idx].shadow_opacity > 0.001) {
					s_vis = vec3(vc_sample_directional_shadow(view_pos, primary_dl_idx));
				}
				sun_geo_shadow = mix(vec3(1.0), s_vis, vs.receive_shadow);
			}
			if (secondary_dl_idx >= 0) {
				vec3 s_vis = vec3(1.0);
#ifdef ENABLE_RT_SHADOWS
				if (directional_lights.data[secondary_dl_idx].rt_shadow_index != 0xFFFFFFFFu) {
					float dl_op = vc_get_dir_shadow_opacity(directional_lights.data[secondary_dl_idx].shadow_opacity, directional_lights.data[secondary_dl_idx].rt_shadow_index);
					vec3 rt_vis = vc_trace_rt_shadow(pos, sec_dir, 1e6, rt_allow_colored, rt_max_bounces);
					s_vis = mix(vec3(1.0 - dl_op), vec3(1.0), rt_vis);
				} else
#endif
				if (directional_lights.data[secondary_dl_idx].shadow_opacity > 0.001) {
					s_vis = vec3(vc_sample_directional_shadow(view_pos, secondary_dl_idx));
				}
				sec_geo_shadow = mix(vec3(1.0), s_vis, vs.receive_shadow);
			}
		}

		vec3 direct_lit = sun_col * sun_geo_shadow * (ms_scatter * powder_mix * 2.4);

		if (has_sec_light) {
			float sec_od = vc_sample_cloud_volumes_density_only(pos + sec_dir * light_ds_base) * light_ds_base * 2.5;
			float sec_trans = exp(-sec_od * vc.light_absorption) * 0.65 + exp(-sec_od * vc.light_absorption * 0.35) * 0.35;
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
					float mid_d = vc_sample_cloud_volumes_density_only(pos + to_l_world * 0.45);
					float p_od = mid_d * d * vc.light_absorption * 0.55;
					float p_trans = exp(-p_od) * 0.6 + exp(-p_od * 0.35) * 0.4;
					float p_cos = dot(rd, to_l_world / d);
					float p_phase = mix(VC_INV_4PI, vc_hg_phase(p_cos, vs.anisotropy), 0.65);

					vec3 l_shadow = vec3(1.0);
					if (can_recv_shadow) {
						float l_op = vc_get_dir_shadow_opacity(omni_lights.data[lidx].shadow_opacity, omni_lights.data[lidx].rt_shadow_index);
						if (l_op > 0.001) {
							vec3 s_vis = vec3(1.0);
#ifdef ENABLE_RT_SHADOWS
							if (omni_lights.data[lidx].rt_shadow_index != 0xFFFFFFFFu) {
								vec3 rt_vis = (d > 0.007) ? vc_trace_rt_shadow(pos, to_l_world / d, d - 0.005, rt_allow_colored, rt_max_bounces) : vec3(1.0);
								s_vis = mix(vec3(1.0 - l_op), vec3(1.0), rt_vis);
							} else
#endif
							if (has_shadow_atlas && omni_lights.data[lidx].shadow_opacity > 0.001) {
								vec4 uv_rect = omni_lights.data[lidx].atlas_rect;
								vec2 flip_offset = omni_lights.data[lidx].direction.xy;
								vec3 local_vert = (omni_lights.data[lidx].shadow_matrix * vec4(view_pos, 1.0)).xyz;
								float shadow_len = length(local_vert);
								vec3 shadow_sample = local_vert / max(shadow_len, 1e-6);
								if (shadow_sample.z >= 0.0) {
									uv_rect.xy += flip_offset;
								}
								shadow_sample.z = 1.0 + abs(shadow_sample.z);
								vec3 spos = vec3(shadow_sample.xy / shadow_sample.z, shadow_len - omni_lights.data[lidx].shadow_bias);
								spos.z = 1.0 - spos.z * inv_r;
								spos.xy = uv_rect.xy + (spos.xy * 0.5 + 0.5) * uv_rect.zw;
								float sdepth = textureLod(shadow_atlas, spos.xy, 0.0).r;
								float s = exp(min(0.0, (spos.z - sdepth)) / max(inv_r, 1e-5) * 10.0);
								s_vis = vec3(mix(1.0 - omni_lights.data[lidx].shadow_opacity, 1.0, s));
							}
							l_shadow = mix(vec3(1.0), s_vis, vs.receive_shadow);
						}
					}
					direct_lit += max(omni_lights.data[lidx].color, vec3(0.0)) * l_shadow * (att * p_trans * p_phase * 4.0 * VC_PI);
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
				vec3 spot_dir = spot_lights.data[lidx].direction;
				float cone_angle = spot_lights.data[lidx].cone_angle;
				float scos = max(dot(-light_rel / d, spot_dir), cone_angle);
				float spot_rim = max(0.0001, (1.0 - scos) / max(1.0 - cone_angle, 1e-5));
				att *= 1.0 - pow(spot_rim, spot_lights.data[lidx].cone_attenuation);
				if (att > 1e-4) {
					vec3 to_l_world = mat3(vc.cam_transform) * light_rel;
					float mid_d = vc_sample_cloud_volumes_density_only(pos + to_l_world * 0.45);
					float p_od = mid_d * d * vc.light_absorption * 0.55;
					float p_trans = exp(-p_od) * 0.6 + exp(-p_od * 0.35) * 0.4;
					float p_cos = dot(rd, to_l_world / d);
					float p_phase = mix(VC_INV_4PI, vc_hg_phase(p_cos, vs.anisotropy), 0.65);

					vec3 l_shadow = vec3(1.0);
					if (can_recv_shadow) {
						float l_op = vc_get_dir_shadow_opacity(spot_lights.data[lidx].shadow_opacity, spot_lights.data[lidx].rt_shadow_index);
						if (l_op > 0.001) {
							vec3 s_vis = vec3(1.0);
#ifdef ENABLE_RT_SHADOWS
							if (spot_lights.data[lidx].rt_shadow_index != 0xFFFFFFFFu) {
								vec3 rt_vis = (d > 0.007) ? vc_trace_rt_shadow(pos, to_l_world / d, d - 0.005, rt_allow_colored, rt_max_bounces) : vec3(1.0);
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
					direct_lit += max(spot_lights.data[lidx].color, vec3(0.0)) * l_shadow * (att * p_trans * p_phase * 4.0 * VC_PI);
				}
			}
		}

		// Local AreaLight3D illumination (LTC polygon + area texture) + Shadow Atlas (Dual-Paraboloid) / HWRT RT shadows.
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
					vec3 light_points[4];
					light_points[0] = light_center - h_w - h_h - view_pos;
					light_points[1] = light_center + h_w - h_h - view_pos;
					light_points[2] = light_center + h_w + h_h - view_pos;
					light_points[3] = light_center - h_w + h_h - view_pos;
					float cutoff = smoothstep(0.0, 0.1, dot(area_dir, l_to_v));
					float ltc_diff = 0.0;
					vec3 tex_col = vec3(1.0);
					ltc_evaluate_diff(light_vec, light_points, area_lights.data[lidx].projector_rect, area_lights.data[lidx].cone_angle, area_light_atlas, area_light_sampler, ltc_diff, tex_col);
					att *= ltc_diff * cutoff;
					if (att > 1e-4) {
						vec3 to_l_world = mat3(vc.cam_transform) * light_rel;
						float mid_d = vc_sample_cloud_volumes_density_only(pos + to_l_world * 0.45);
						float p_od = mid_d * d_raw * vc.light_absorption * 0.55;
						float p_trans = exp(-p_od) * 0.6 + exp(-p_od * 0.35) * 0.4;
						float p_cos = dot(rd, mat3(vc.cam_transform) * light_vec);
						float p_phase = mix(VC_INV_4PI, vc_hg_phase(p_cos, vs.anisotropy), 0.65);

						vec3 l_shadow = vec3(1.0);
						if (can_recv_shadow) {
							float l_op = vc_get_dir_shadow_opacity(area_lights.data[lidx].shadow_opacity, area_lights.data[lidx].rt_shadow_index);
							if (l_op > 0.001) {
								vec3 s_vis = vec3(1.0);
#ifdef ENABLE_RT_SHADOWS
								if (area_lights.data[lidx].rt_shadow_index != 0xFFFFFFFFu) {
									vec3 rt_vis = (d_raw > 0.007) ? vc_trace_rt_shadow(pos, to_l_world / d_raw, d_raw - 0.005, rt_allow_colored, rt_max_bounces) : vec3(1.0);
									s_vis = mix(vec3(1.0 - l_op), vec3(1.0), rt_vis);
								} else
#endif
								if (has_shadow_atlas && area_lights.data[lidx].shadow_opacity > 0.001) {
									vec4 uv_rect = area_lights.data[lidx].atlas_rect;
									vec3 local_vert = (area_lights.data[lidx].shadow_matrix * vec4(view_pos, 1.0)).xyz;
									float shadow_len = length(local_vert);
									vec3 shadow_sample = local_vert / max(shadow_len, 1e-6);
									shadow_sample.z = 1.0 + abs(shadow_sample.z);
									vec3 spos = vec3(shadow_sample.xy / shadow_sample.z, shadow_len - area_lights.data[lidx].shadow_bias);
									spos.z = 1.0 - spos.z * inv_center_range;
									spos.xy = uv_rect.xy + (spos.xy * 0.5 + 0.5) * uv_rect.zw;
									float sdepth = textureLod(shadow_atlas, spos.xy, 0.0).r;
									float s = exp(min(0.0, (spos.z - sdepth)) / max(inv_center_range, 1e-5) * 10.0);
									s_vis = vec3(mix(1.0 - area_lights.data[lidx].shadow_opacity, 1.0, s));
								}
								l_shadow = mix(vec3(1.0), s_vis, vs.receive_shadow);
							}
						}
						direct_lit += max(area_lights.data[lidx].color * tex_col, vec3(0.0)) * l_shadow * (att * p_trans * p_phase * 4.0 * VC_PI);
					}
				}
			}
		}

		float sun_shadow_luma = max(sun_geo_shadow.r, max(sun_geo_shadow.g, sun_geo_shadow.b));
		float amb_ao = mix(1.0, exp(-od_light * 0.35), 0.6) * mix(0.75, 1.0, sun_shadow_luma);
		float sigma_t = dens * local_abs;
		vec3 scatter_col = (direct_lit + sky_amb * amb_ao * 0.85) * vs.tint + vs.emission / max(local_abs, 0.05);

		float step_T = exp(-sigma_t * ds);
		vec3 step_int = (scatter_col - scatter_col * step_T) / max(sigma_t, 1e-5);
		float w = transmittance * (1.0 - step_T);
		accum += transmittance * step_int * sigma_t;
		dist_sum += t * w;
		weight_sum += w;
		transmittance *= step_T;
	}

	if (weight_sum > 1e-4) {
		out_vol_dist = dist_sum / weight_sum;
	}
	// Remap the early-out floor (0.015) cleanly to 0.0 so optically thick volumes fully occlude bright HDR specular behind them.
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

	// Reconstruct world-space ray direction.
	vec4 view_far = vc.inv_projection * vec4(ndc, 0.0, 1.0);
	view_far.xyz /= view_far.w;
	vec3 rd = normalize(mat3(vc.cam_transform) * normalize(view_far.xyz));

	// Read conservative furthest linear scene distance precomputed by volumetric_cloud_prepass.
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
		// Composite near-field CloudVolume3D in front of far-field sky clouds.
		cloud.rgb = vol_cloud.rgb + cloud.rgb * vol_cloud.a;
		cloud.a *= vol_cloud.a;
		if (vol_cloud.a < 0.995) {
			cloud_dist = min(cloud_dist, vol_dist);
		}
	}

	imageStore(raw_color_out, px, cloud);
	imageStore(raw_depth_out, px, vec4(cloud_dist, scene_dist, 0.0, 0.0));
}
