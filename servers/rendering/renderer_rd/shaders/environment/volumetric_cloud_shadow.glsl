#[compute]

#version 450

#VERSION_DEFINES

#include "volumetric_cloud_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 1) uniform restrict writeonly image2D shadow_map_out;
layout(set = 0, binding = 2) uniform sampler2D weather_tex;
layout(set = 0, binding = 3) uniform sampler3D shape_tex;
layout(set = 0, binding = 4) uniform sampler3D detail_tex;
layout(set = 0, binding = 5) uniform sampler2D height_profile_1_tex;
layout(set = 0, binding = 6) uniform sampler2D height_profile_2_tex;
layout(set = 0, binding = 7, std430) readonly buffer CloudVolumeBuffer {
	CloudVolumeGPU data[];
}
cloud_volumes;

layout(push_constant, std430) uniform ShadowPushConstant {
	vec2 center_xz;
	float radius;
	float strength;
	int shadow_size;
	float _pad0;
	float _pad1;
	float _pad2;
}
sp;

float vc_shadow_sample_volumes(vec3 world_pos) {
	int count = min(vc.cloud_volume_count, 32);
	float add_dens = 0.0;
	float sub_dens = 0.0;
	for (int i = 0; i < count; ++i) {
		CloudVolumeGPU v = cloud_volumes.data[i];
		if (v.wind_detail_shadow.w < 0.5) {
			continue;
		}
		vec3 half_size = v.half_size_shape.xyz;
		vec3 lp = vc_vol_to_local_pos(v, world_pos);
		if (any(greaterThan(abs(lp), half_size))) {
			continue;
		}
		float shape_w = vc_vol_shape_weight(lp, half_size, v.half_size_shape.w, max(v.density_cov_fade_blend.z, 0.45));
		if (shape_w <= 0.001) {
			continue;
		}
		float vol_dens = v.density_cov_fade_blend.x;
		if (v.density_cov_fade_blend.w > 0.5) {
			sub_dens += shape_w * max(vol_dens, 0.05) * 4.0;
			continue;
		}
		float cov = v.density_cov_fade_blend.y;
		float n_scale = max(v.albedo_scale.w, 0.05);
		vec3 wpos = vec3(world_pos.x - v.wind_detail_shadow.x, world_pos.y, world_pos.z - v.wind_detail_shadow.y);
		vec4 shape_s = textureLod(shape_tex, wpos / (24.0 * n_scale), 0.0);
		float low_fbm = shape_s.g * 0.625 + shape_s.b * 0.25 + shape_s.a * 0.125;
		float base_c = vc_remap(shape_s.r, -(1.0 - low_fbm) * 0.85, 1.0, 0.0, 1.0) * shape_w;
		float d = clamp(vc_remap(base_c, 1.0 - cov, 1.0, 0.0, 1.0), 0.0, 1.0);
		// Soft penumbra falloff for natural cloud shadows without hard cutoff edges.
		add_dens += (d * shape_w) * vol_dens * 1.4;
	}
	return max(add_dens - sub_dens, 0.0);
}

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (px.x >= sp.shadow_size || px.y >= sp.shadow_size) {
		return;
	}

	float sun_up = smoothstep(0.01, 0.14, vc.sun_direction.y);
	if (sun_up <= 0.001 || sp.strength <= 0.001) {
		imageStore(shadow_map_out, px, vec4(1.0, 1.0, -32000.0, -32000.0));
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / float(sp.shadow_size);
	vec2 hit_xz = sp.center_xz + (uv - 0.5) * (2.0 * sp.radius);

	vec3 ro = vec3(hit_xz.x, vc.cloud_floor, hit_xz.y);
	vec3 rd = vc.sun_direction;

	float thickness = max(vc.cloud_ceiling - vc.cloud_floor, 10.0);
	float od_sky = 0.0;
	if (vc.sky_cloud_active > 0.5) {
		// Account for planetary curvature at the horizontal cloud_floor reference point.
		float dy = max(vc.sun_direction.y, 0.12);
		float march_len = thickness / dy;

		const int SHADOW_STEPS = 16;
		float ds = march_len / float(SHADOW_STEPS);
		for (int i = 0; i < SHADOW_STEPS; ++i) {
			float t = (float(i) + 0.5) * ds;
			vec3 pos = ro + rd * t;
			float d = vc_sample_density(pos, false, weather_tex, shape_tex, detail_tex, height_profile_1_tex, height_profile_2_tex);
			od_sky += d * ds;
		}
	}

	// Lightweight ground shadow projection for ground-level CloudVolume3D nodes (aligned to Forward+ dy >= 0.12 slope & disjoint span merging).
	// Also record caster world-Y bounds (vol_bot_y, vol_top_y) so surfaces above a CloudVolume3D never receive upward-projected shadows.
	float od_vol = 0.0;
	float vol_bot_y = -32000.0;
	float vol_top_y = -32000.0;
	int vcount = min(vc.cloud_volume_count, 32);
	if (vcount > 0) {
		float vol_dy = max(vc.sun_direction.y, 0.12);
		vec3 vol_rd = normalize(vec3(vc.sun_direction.x, vol_dy, vc.sun_direction.z));
		vec2 spans[8];
		int span_count = 0;
		for (int i = 0; i < vcount; ++i) {
			CloudVolumeGPU v = cloud_volumes.data[i];
			if (v.density_cov_fade_blend.w > 0.5 || v.wind_detail_shadow.w < 0.5) {
				continue;
			}
			vec3 lro = vc_vol_to_local_pos(v, ro);
			vec3 lrd = vc_vol_to_local_dir(v, vol_rd);
			float t0, t1;
			if (vc_vol_intersect_box(lro, lrd, v.half_size_shape.xyz, t0, t1)) {
				if (t1 > t0 + 0.01) {
					if (span_count < 8) {
						spans[span_count++] = vec2(t0, t1);
					} else {
						spans[7] = vec2(min(spans[7].x, t0), max(spans[7].y, t1));
					}
				}
			}
		}
		if (span_count > 0) {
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
			vol_bot_y = clamp((ro + vol_rd * spans[0].x).y, -32000.0, 32000.0);
			vol_top_y = clamp((ro + vol_rd * spans[merged_count - 1].y).y, -32000.0, 32000.0);
			float active_len = 0.0;
			for (int i = 0; i < merged_count; ++i) {
				active_len += spans[i].y - spans[i].x;
			}
			if (active_len > 0.01) {
				const int VOL_SHADOW_STEPS = 12;
				float vds = active_len / float(VOL_SHADOW_STEPS);
				for (int i = 0; i < VOL_SHADOW_STEPS; ++i) {
					float rem = (float(i) + 0.5) * vds;
					float t = spans[merged_count - 1].y;
					for (int si = 0; si < merged_count; ++si) {
						float slen = spans[si].y - spans[si].x;
						if (rem <= slen || si == merged_count - 1) {
							t = spans[si].x + min(rem, slen);
							break;
						}
						rem -= slen;
					}
					od_vol += vc_shadow_sample_volumes(ro + vol_rd * t) * vds;
				}
			}
		}
	}

	float sigma_shadow = (3000.0 / thickness) * 0.018 * vc.light_absorption;
	float trans_sky = exp(-od_sky * sigma_shadow);
	float trans_vol = exp(-od_vol * vc.light_absorption);

	// Smooth border fade near the outer 8% of the shadow map so coverage never hard-clips.
	vec2 edge = smoothstep(vec2(0.0), vec2(0.08), uv) * smoothstep(vec2(1.0), vec2(0.92), uv);
	float mask = sp.strength * sun_up * edge.x * edge.y;
	float s_sky = mix(1.0, trans_sky, mask);
	float s_vol = mix(1.0, trans_vol, mask);

	imageStore(shadow_map_out, px, vec4(s_sky, s_vol, vol_bot_y, vol_top_y));
}
