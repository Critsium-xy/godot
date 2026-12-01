#[compute]

#version 450

#VERSION_DEFINES

#include "volumetric_cloud_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#ifdef MODE_SKY_2D

layout(r16f, set = 0, binding = 1) uniform restrict writeonly image2D shadow_map_out;
layout(set = 0, binding = 2) uniform sampler2D weather_tex;
layout(set = 0, binding = 3) uniform sampler3D shape_tex;
layout(set = 0, binding = 4) uniform sampler3D detail_tex;
layout(set = 0, binding = 5) uniform sampler2D height_profile_1_tex;
layout(set = 0, binding = 6) uniform sampler2D height_profile_2_tex;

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

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (px.x >= sp.shadow_size || px.y >= sp.shadow_size) {
		return;
	}

	float sun_up = smoothstep(0.01, 0.14, vc.sun_direction.y);
	if (sun_up <= 0.001 || sp.strength <= 0.001 || vc.sky_cloud_active < 0.5) {
		imageStore(shadow_map_out, px, vec4(1.0, 0.0, 0.0, 0.0));
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / float(sp.shadow_size);
	vec2 hit_xz = sp.center_xz + (uv - 0.5) * (2.0 * sp.radius);

	vec3 ro = vec3(hit_xz.x, vc.cloud_floor, hit_xz.y);
	vec3 rd = vc.sun_direction;

	float thickness = max(vc.cloud_ceiling - vc.cloud_floor, 10.0);
	float dy = max(vc.sun_direction.y, 0.12);
	float march_len = thickness / dy;

	const int SHADOW_STEPS = 16;
	float ds = march_len / float(SHADOW_STEPS);
	float od_sky = 0.0;
	for (int i = 0; i < SHADOW_STEPS; ++i) {
		float t = (float(i) + 0.5) * ds;
		vec3 pos = ro + rd * t;
		float d = vc_sample_density(pos, 0.0, 0.0, weather_tex, shape_tex, detail_tex, height_profile_1_tex, height_profile_2_tex, 0.5);
		od_sky += d * ds;
	}

	float sigma_shadow = (3000.0 / thickness) * 0.018 * vc.light_absorption;
	float trans = exp(-od_sky * sigma_shadow);

	// Smooth border fade near the outer 8% of the shadow map so coverage never hard-clips.
	vec2 edge = smoothstep(vec2(0.0), vec2(0.08), uv) * smoothstep(vec2(1.0), vec2(0.92), uv);
	float mask = sp.strength * sun_up * edge.x * edge.y;
	float shadow_val = mix(1.0, trans, mask);

	imageStore(shadow_map_out, px, vec4(shadow_val, 0.0, 0.0, 0.0));
}

#endif // MODE_SKY_2D

#ifdef MODE_VOLUME_3D

layout(r16f, set = 0, binding = 1) uniform restrict writeonly image3D vol_shadow_map_out;
layout(set = 0, binding = 2) uniform sampler3D shape_tex;
layout(set = 0, binding = 3, std430) readonly buffer CloudVolumeBuffer {
	CloudVolumeGPU data[];
}
cloud_volumes;
layout(set = 0, binding = 4) uniform sampler3D custom_vol_albedo_density[8];

float vc_shadow_sample_custom_d(int slot, vec3 uvw) {
	if (slot == 0) {
		return textureLod(custom_vol_albedo_density[0], uvw, 0.0).a;
	} else if (slot == 1) {
		return textureLod(custom_vol_albedo_density[1], uvw, 0.0).a;
	} else if (slot == 2) {
		return textureLod(custom_vol_albedo_density[2], uvw, 0.0).a;
	} else if (slot == 3) {
		return textureLod(custom_vol_albedo_density[3], uvw, 0.0).a;
	} else if (slot == 4) {
		return textureLod(custom_vol_albedo_density[4], uvw, 0.0).a;
	} else if (slot == 5) {
		return textureLod(custom_vol_albedo_density[5], uvw, 0.0).a;
	} else if (slot == 6) {
		return textureLod(custom_vol_albedo_density[6], uvw, 0.0).a;
	}
	return textureLod(custom_vol_albedo_density[7], uvw, 0.0).a;
}

layout(push_constant, std430) uniform VolShadowPushConstant {
	vec2 center_xz;
	float radius;
	float vol_min_y;
	float vol_max_y;
	int map_size;
	int map_slices;
	float _pad0;
}
vp;

float vc_shadow_sample_volumes(vec3 world_pos, out float out_max_strength) {
	int count = min(vc.cloud_volume_count, 32);
	float add_dens = 0.0;
	float sub_dens = 0.0;
	float max_str = 0.0;
	for (int i = 0; i < count; ++i) {
		CloudVolumeGPU v = cloud_volumes.data[i];
		float str = v.wind_detail_shadow.w;
		if (str <= 0.001) {
			continue;
		}
		vec3 half_size = v.half_size_shape.xyz;
		vec3 lp = vc_vol_to_local_pos(v, world_pos);
		if (any(greaterThan(abs(lp), half_size))) {
			continue;
		}
		float vol_dens = v.density_cov_fade_blend.x;
		int mat_slot = int(round(v.custom_params.x));
		if (mat_slot >= 0 && mat_slot < 8) {
			vec3 uvw = clamp(lp / max(half_size * 2.0, vec3(0.1)) + 0.5, vec3(0.0), vec3(1.0));
			float d = max(vc_shadow_sample_custom_d(mat_slot, uvw), 0.0);
			if (v.density_cov_fade_blend.w > 0.5) {
				sub_dens += d * max(vol_dens, 0.05) * 4.0;
				continue;
			}
			float vol_abs = max(v.shadow_optical.y, 0.05);
			add_dens += d * max(vol_dens, 0.01) * vol_abs * str * 2.2;
			max_str = max(max_str, str);
			continue;
		}
		float softness = clamp(v.shadow_optical.x, 0.0, 1.0);
		float fade = mix(v.density_cov_fade_blend.z, max(v.density_cov_fade_blend.z, 0.65), softness);
		float shape_w = vc_vol_shape_weight(lp, half_size, v.half_size_shape.w, fade);
		if (shape_w <= 0.001) {
			continue;
		}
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
		float penumbra = mix(d, d * shape_w, softness);
		float vol_abs = max(v.shadow_optical.y, 0.05);
		add_dens += penumbra * vol_dens * vol_abs * str * 2.2;
		max_str = max(max_str, str);
	}
	out_max_strength = max_str;
	return max(add_dens - sub_dens, 0.0);
}

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (px.x >= vp.map_size || px.y >= vp.map_size) {
		return;
	}

	float sun_up = smoothstep(0.01, 0.14, vc.sun_direction.y);
	int vcount = min(vc.cloud_volume_count, 32);
	if (sun_up <= 0.001 || vcount <= 0) {
		for (int k = 0; k < vp.map_slices; ++k) {
			imageStore(vol_shadow_map_out, ivec3(px, k), vec4(1.0, 0.0, 0.0, 0.0));
		}
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / float(vp.map_size);
	vec2 ref_xz = vp.center_xz + (uv - 0.5) * (2.0 * vp.radius);
	float dy = max(vc.sun_direction.y, 0.12);
	vec2 slope_xz = vc.sun_direction.xz / dy;

	// Oblique sun-aligned ray passing through (ref_xz.x, vol_min_y, ref_xz.y).
	vec3 ray_ro = vec3(ref_xz.x, vp.vol_min_y, ref_xz.y);
	vec3 ray_rd = normalize(vec3(slope_xz.x, 1.0, slope_xz.y));

	// Fast ray-box early-out: if this oblique column misses every ADD volume, fill 1.0 without sampling 3D noise.
	bool hit_any = false;
	for (int i = 0; i < vcount; ++i) {
		CloudVolumeGPU v = cloud_volumes.data[i];
		if (v.density_cov_fade_blend.w > 0.5 || v.wind_detail_shadow.w <= 0.001) {
			continue;
		}
		vec3 lro = vc_vol_to_local_pos(v, ray_ro);
		vec3 lrd = vc_vol_to_local_dir(v, ray_rd);
		float t0, t1;
		if (vc_vol_intersect_box(lro, lrd, v.half_size_shape.xyz, t0, t1) && t1 > t0 + 0.01) {
			hit_any = true;
			break;
		}
	}

	if (!hit_any) {
		for (int k = 0; k < vp.map_slices; ++k) {
			imageStore(vol_shadow_map_out, ivec3(px, k), vec4(1.0, 0.0, 0.0, 0.0));
		}
		return;
	}

	float y_span = max(vp.vol_max_y - vp.vol_min_y, 1.0);
	float dh = y_span / float(vp.map_slices);
	float ds = dh * length(vec3(slope_xz.x, 1.0, slope_xz.y));
	vec2 edge = smoothstep(vec2(0.0), vec2(0.06), uv) * smoothstep(vec2(1.0), vec2(0.94), uv);
	float border_mask = sun_up * edge.x * edge.y;

	// Prefix-sum optical depth from TOP slice (vol_max_y) down to BOTTOM slice (vol_min_y).
	// Each slice k stores transmittance accumulated strictly ABOVE slice k -> zero upward shadow projection!
	float od = 0.0;
	for (int k = vp.map_slices - 1; k >= 0; --k) {
		float y_center = vp.vol_min_y + (float(k) + 0.5) * dh;
		float y_hi = y_center + 0.25 * dh;
		float y_lo = y_center - 0.25 * dh;

		vec3 p_hi = vec3(ref_xz.x + slope_xz.x * (y_hi - vp.vol_min_y), y_hi, ref_xz.y + slope_xz.y * (y_hi - vp.vol_min_y));
		vec3 p_lo = vec3(ref_xz.x + slope_xz.x * (y_lo - vp.vol_min_y), y_lo, ref_xz.y + slope_xz.y * (y_lo - vp.vol_min_y));

		float s_dummy;
		od += vc_shadow_sample_volumes(p_hi, s_dummy) * (ds * 0.5);
		float trans = exp(-od * vc.light_absorption);
		float val = mix(1.0, trans, border_mask);
		imageStore(vol_shadow_map_out, ivec3(px, k), vec4(val, 0.0, 0.0, 0.0));
		od += vc_shadow_sample_volumes(p_lo, s_dummy) * (ds * 0.5);
	}
}

#endif // MODE_VOLUME_3D
