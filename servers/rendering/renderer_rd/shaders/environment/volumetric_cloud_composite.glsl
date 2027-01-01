#[compute]

#version 450

#VERSION_DEFINES

#include "volumetric_cloud_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#ifdef MODE_SKY_BAKED_GOD_RAYS

layout(rgba16f, set = 0, binding = 1) uniform restrict writeonly image2D god_rays_out;
layout(r32f, set = 0, binding = 2) uniform restrict writeonly image2D god_rays_depth_out;
layout(set = 0, binding = 3) uniform sampler2D full_depth_tex;
layout(set = 0, binding = 4) uniform sampler2D cloud_shadow_map;
layout(set = 0, binding = 5) uniform sampler2D transmittance_lut;

void main() {
	ivec2 hpx = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(hpx, vc.god_rays_size))) {
		return;
	}

	ivec2 full_px = min(hpx * 2, vc.full_size - ivec2(1));
	float full_z = texelFetch(full_depth_tex, full_px, 0).r;
	vec2 uv = (vec2(full_px) + 0.5) / vec2(vc.full_size);
	vec2 ndc = uv * 2.0 - 1.0;

	vec4 view_far = vc.inv_projection * vec4(ndc, 0.0, 1.0);
	view_far.xyz /= view_far.w;
	vec3 rd = normalize(mat3(vc.cam_transform) * normalize(view_far.xyz));

	float full_dist = 200000.0;
	if (full_z > 1e-6) {
		vec4 view_p = vc.inv_projection * vec4(ndc, full_z, 1.0);
		view_p.xyz /= view_p.w;
		full_dist = length(view_p.xyz);
	}

	float shaft_jitter = fract(52.9829189 * fract(dot(vec2(hpx), vec2(0.06711056, 0.00583715))));
	vec4 shafts = vc_march_god_rays(vc.cam_pos, rd, full_dist, shaft_jitter, transmittance_lut, cloud_shadow_map);
	imageStore(god_rays_out, hpx, shafts);
	imageStore(god_rays_depth_out, hpx, vec4(full_dist, 0.0, 0.0, 0.0));
}

#else

layout(rgba16f, set = 0, binding = 1) uniform image2D scene_color_io;
layout(set = 0, binding = 2) uniform sampler2D full_depth_tex;
#ifdef MODE_SKY_BAKED
layout(set = 0, binding = 3) uniform sampler2D sky_baked_from_tex;
layout(set = 0, binding = 4) uniform sampler2D sky_baked_to_tex;
layout(set = 0, binding = 6) uniform sampler2D cloud_shadow_map;
layout(set = 0, binding = 7) uniform sampler2D transmittance_lut;
layout(set = 0, binding = 8) uniform sampler2D god_rays_tex;
layout(set = 0, binding = 9) uniform sampler2D god_rays_depth_tex;

// Ringing-free 4-tap cubic B-spline filter (shared UVs/weights when cross-fading two octahedral snapshots).
void vc_bicubic_coords(vec2 uv, vec2 tex_size, out vec2 tc0, out vec2 tc1, out vec2 g1) {
	vec2 p = uv * tex_size - 0.5;
	vec2 i = floor(p);
	vec2 f = p - i;
	vec2 f2 = f * f;
	vec2 f3 = f2 * f;

	vec2 w0 = (1.0 / 6.0) * (1.0 - 3.0 * f + 3.0 * f2 - f3);
	vec2 w1 = (1.0 / 6.0) * (4.0 - 6.0 * f2 + 3.0 * f3);
	vec2 w2 = (1.0 / 6.0) * (1.0 + 3.0 * f + 3.0 * f2 - f3);
	vec2 w3 = (1.0 / 6.0) * f3;

	vec2 g0 = w0 + w1;
	g1 = w2 + w3;
	vec2 h0 = (w1 / max(g0, vec2(1e-5))) - 0.5 + i;
	vec2 h1 = (w3 / max(g1, vec2(1e-5))) + 1.5 + i;

	vec2 inv_size = 1.0 / tex_size;
	vec2 half_px = vec2(0.5) * inv_size;
	tc0 = clamp(h0 * inv_size, half_px, vec2(1.0) - half_px);
	tc1 = clamp(h1 * inv_size, half_px, vec2(1.0) - half_px);
}

vec4 vc_fetch_bicubic(sampler2D tex, vec2 tc0, vec2 tc1, vec2 g1) {
	vec4 s00 = textureLod(tex, vec2(tc0.x, tc0.y), 0.0);
	vec4 s10 = textureLod(tex, vec2(tc1.x, tc0.y), 0.0);
	vec4 s01 = textureLod(tex, vec2(tc0.x, tc1.y), 0.0);
	vec4 s11 = textureLod(tex, vec2(tc1.x, tc1.y), 0.0);
	return mix(mix(s00, s10, g1.x), mix(s01, s11, g1.x), g1.y);
}
#else
layout(set = 0, binding = 3) uniform sampler2D cloud_color_tex;
layout(set = 0, binding = 4) uniform sampler2D cloud_depth_tex;
#endif
layout(set = 0, binding = 5) uniform sampler3D volumetric_fog_tex;

// Energy-conserving Cloud <-> VolumetricFog compositing:
// scene already contains (bg * T_fog_bg + L_fog_bg), so placing a cloud at view-depth cloud_view_z
// yields: final = scene * T_cloud + C_cloud * T_fog_cloud + L_fog_cloud * (1 - T_cloud).
vec3 vc_composite_with_vfog(vec3 scene_rgb, vec4 cloud, vec2 uv, float cloud_view_z, bool is_sky_pixel) {
	if (vc.volumetric_fog_enabled < 0.5) {
		return scene_rgb * cloud.a + cloud.rgb;
	}
	float fog_z = clamp(cloud_view_z * vc.volumetric_fog_inv_length, 0.0, 1.0);
	if (fog_z < 1.0) {
		fog_z = pow(fog_z, vc.volumetric_fog_inv_detail_spread);
	}
	vec4 vfog = textureLod(volumetric_fog_tex, vec3(uv, fog_z), 0.0);
	float affect = is_sky_pixel ? vc.volumetric_fog_sky_affect : 1.0;
	float t_fog = mix(1.0, vfog.a, affect);
	vec3 l_fog = vfog.rgb * affect;
	return scene_rgb * cloud.a + cloud.rgb * t_fog + l_fog * (1.0 - cloud.a);
}

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(px, vc.full_size))) {
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / vec2(vc.full_size);
	float full_z = texelFetch(full_depth_tex, px, 0).r;

#ifdef MODE_SKY_BAKED
	// Sky-Baked mode: ultra-low-cost, zero-noise octahedral clouds + world-space 3D God Rays.
	bool is_sky = full_z <= 1e-6;
	bool god_rays_active = (vc.god_rays_intensity > 0.001 || vc.god_rays_shadow_darkening > 0.001) && vc.god_rays_density > 0.001 && vc.shadow_map_bounds.z > 0.0;
	if (!is_sky && !god_rays_active) {
		return;
	}

	vec2 ndc = uv * 2.0 - 1.0;
	vec3 rd = vec3(0.0, 1.0, 0.0);
	bool rd_computed = false;

	vec4 cloud = vec4(0.0, 0.0, 0.0, 1.0);
	float cloud_view_z = 200000.0;
	if (is_sky) {
		vec4 view_far = vc.inv_projection * vec4(ndc, 0.0, 1.0);
		view_far.xyz /= view_far.w;
		vec3 view_dir = normalize(view_far.xyz);
		rd = normalize(mat3(vc.cam_transform) * view_dir);
		rd_computed = true;

		vec2 oct_uv = vc_dir_to_oct(rd);
		vec2 baked_sz = vec2(max(vc.sky_baked_size, ivec2(1)));
		vec2 tc0, tc1, g1;
		vc_bicubic_coords(oct_uv, baked_sz, tc0, tc1, g1);

		float b = clamp(vc.sky_baked_blend, 0.0, 1.0);
		if (b <= 0.001) {
			cloud = vc_fetch_bicubic(sky_baked_from_tex, tc0, tc1, g1);
		} else if (b >= 0.999) {
			cloud = vc_fetch_bicubic(sky_baked_to_tex, tc0, tc1, g1);
		} else {
			vec4 c_from = vc_fetch_bicubic(sky_baked_from_tex, tc0, tc1, g1);
			vec4 c_to = vc_fetch_bicubic(sky_baked_to_tex, tc0, tc1, g1);
			cloud = mix(c_from, c_to, b);
		}

		if (vc.volumetric_fog_enabled > 0.5) {
			float t_start, t_end;
			if (vc_intersect_cloud_layer(vc.cam_pos, rd, 200000.0, t_start, t_end)) {
				cloud_view_z = t_start * abs(view_dir.z);
			}
		}
	}

	vec4 shafts = vec4(0.0, 0.0, 0.0, 1.0);
	if (god_rays_active) {
		float full_dist = 200000.0;
		if (!is_sky) {
			vec4 view_p = vc.inv_projection * vec4(ndc, full_z, 1.0);
			view_p.xyz /= view_p.w;
			full_dist = length(view_p.xyz);
		}
		if (vc.god_rays_size.x > 0 && vc.god_rays_size.y > 0) {
			// Depth-aware 2x2 bilateral upsample of half-res god rays (exact center alignment at even pixels).
			vec2 half_coord = vec2(px) * 0.5;
			ivec2 base_hp = ivec2(floor(half_coord));
			vec2 frac_hp = clamp(half_coord - vec2(base_hp), vec2(0.0), vec2(1.0));
			const ivec2 OFF2[4] = ivec2[](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(1, 1));
			float bil_w[4] = float[](
					(1.0 - frac_hp.x) * (1.0 - frac_hp.y),
					frac_hp.x * (1.0 - frac_hp.y),
					(1.0 - frac_hp.x) * frac_hp.y,
					frac_hp.x * frac_hp.y);

			vec4 accum = vec4(0.0);
			float wsum = 0.0;
			for (int k = 0; k < 4; ++k) {
				ivec2 hp = clamp(base_hp + OFF2[k], ivec2(0), vc.god_rays_size - ivec2(1));
				float h_dist = texelFetch(god_rays_depth_tex, hp, 0).r;
				bool h_is_sky = h_dist > VC_SKY_DIST_THRESHOLD;
				if (is_sky != h_is_sky) {
					continue;
				}
				float depth_w = 1.0;
				if (!is_sky) {
					float rel_err = abs(full_dist - h_dist) / max(min(full_dist, h_dist), 5.0);
					depth_w = exp(-rel_err * 12.0);
				}
				float w = (bil_w[k] + 1e-4) * depth_w;
				if (w <= 1e-6) {
					continue;
				}
				accum += texelFetch(god_rays_tex, hp, 0) * w;
				wsum += w;
			}
			if (wsum > 1e-5) {
				shafts = accum / wsum;
			} else if (full_dist > 10.0) {
				// Rare 1px silhouette fallback where all 4 half-res neighbors sit on the opposite side of a depth edge.
				if (!rd_computed) {
					vec4 view_far = vc.inv_projection * vec4(ndc, 0.0, 1.0);
					view_far.xyz /= view_far.w;
					rd = normalize(mat3(vc.cam_transform) * normalize(view_far.xyz));
				}
				float shaft_jitter = fract(52.9829189 * fract(dot(vec2(px), vec2(0.06711056, 0.00583715))));
				shafts = vc_march_god_rays(vc.cam_pos, rd, full_dist, shaft_jitter, transmittance_lut, cloud_shadow_map);
			}
		} else {
			if (!rd_computed) {
				vec4 view_far = vc.inv_projection * vec4(ndc, 0.0, 1.0);
				view_far.xyz /= view_far.w;
				rd = normalize(mat3(vc.cam_transform) * normalize(view_far.xyz));
			}
			float shaft_jitter = fract(52.9829189 * fract(dot(vec2(px), vec2(0.06711056, 0.00583715))));
			shafts = vc_march_god_rays(vc.cam_pos, rd, full_dist, shaft_jitter, transmittance_lut, cloud_shadow_map);
		}
	}

	if (cloud.a >= 0.999 && shafts.a >= 0.999 && dot(shafts.rgb, vec3(1.0)) <= 1e-4) {
		return;
	}

	vec4 scene = imageLoad(scene_color_io, px);
	scene.rgb = vc_composite_with_vfog(scene.rgb, cloud, uv, cloud_view_z, is_sky) * shafts.a + shafts.rgb;
	imageStore(scene_color_io, px, scene);

#else
	// Volumetric mode: depth-aware 2x2 bilateral upsample (spatial denoise already ran at low-res in volumetric_cloud_denoise).
	vec2 ndc = uv * 2.0 - 1.0;
	float full_dist = 200000.0;
	if (full_z > 1e-6) {
		vec4 view_p = vc.inv_projection * vec4(ndc, full_z, 1.0);
		view_p.xyz /= view_p.w;
		full_dist = length(view_p.xyz);
	}

	vec2 low_coord = uv * vec2(vc.render_size) - 0.5;
	ivec2 base_px = ivec2(floor(low_coord));
	vec2 frac_uv = clamp(low_coord - vec2(base_px), vec2(0.0), vec2(1.0));

	// Depth-aware 2x2 bilateral upsampling prevents halos around mountain/building silhouettes.
	const ivec2 OFF2[4] = ivec2[](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(1, 1));
	float bil_w[4] = float[](
			(1.0 - frac_uv.x) * (1.0 - frac_uv.y),
			frac_uv.x * (1.0 - frac_uv.y),
			(1.0 - frac_uv.x) * frac_uv.y,
			frac_uv.x * frac_uv.y);

	vec4 accum = vec4(0.0);
	float accum_cloud_dist = 0.0;
	float wsum = 0.0;
	bool full_is_sky = full_dist > VC_SKY_DIST_THRESHOLD;

	for (int k = 0; k < 4; ++k) {
		ivec2 lp = clamp(base_px + OFF2[k], ivec2(0), vc.render_size - ivec2(1));
		vec2 d_info = texelFetch(cloud_depth_tex, lp, 0).rg;
		float low_scene_dist = d_info.g;
		bool low_is_sky = low_scene_dist > VC_SKY_DIST_THRESHOLD;

		// Hard sky/foreground silhouette isolation: never bleed bright HDR sky clouds onto dark foreground
		// foliage/mountains (or dark foreground onto sky gaps between leaves).
		if (full_is_sky != low_is_sky) {
			continue;
		}

		float depth_w = 1.0;
		if (!full_is_sky) {
			float rel_err = abs(full_dist - low_scene_dist) / max(min(full_dist, low_scene_dist), 5.0);
			depth_w = exp(-rel_err * 16.0);
			// Reject clouds that lie behind this full-res foreground pixel (e.g. a cell whose furthest depth saw deeper terrain).
			if (low_scene_dist > full_dist * 1.12 && d_info.r > full_dist * 1.05) {
				depth_w = 0.0;
			}
		}

		// Small epsilon prevents dropping the sole matching silhouette neighbor when frac_uv lands on 0 or 1.
		float w = (bil_w[k] + 1e-4) * depth_w;
		if (w <= 1e-6) {
			continue;
		}
		vec4 c = texelFetch(cloud_color_tex, lp, 0);
		accum += c * w;
		accum_cloud_dist += d_info.r * w;
		wsum += w;
	}

	vec4 cloud;
	float cloud_dist;
	if (wsum > 1e-5) {
		cloud = accum / wsum;
		cloud_dist = accum_cloud_dist / wsum;
	} else if (full_is_sky) {
		// Furthest-depth prepass guarantees the enclosing low-res texel is sky for every sky pixel.
		ivec2 self_lp = clamp(ivec2(uv * vec2(vc.render_size)), ivec2(0), vc.render_size - ivec2(1));
		cloud = texelFetch(cloud_color_tex, self_lp, 0);
		cloud_dist = texelFetch(cloud_depth_tex, self_lp, 0).r;
	} else {
		// Thin foreground silhouette (e.g. tree branch / leaf) whose 4 low-res neighbors all touched sky:
		// never fall back to sampling bright sky clouds onto foreground geometry.
		cloud = vec4(0.0, 0.0, 0.0, 1.0);
		cloud_dist = full_dist;
	}

	if (cloud.a >= 0.999 && dot(cloud.rgb, vec3(1.0)) <= 1e-4) {
		return;
	}

	vec4 scene = imageLoad(scene_color_io, px);
	float cloud_view_z = cloud_dist;
	if (vc.volumetric_fog_enabled > 0.5) {
		vec4 view_far = vc.inv_projection * vec4(ndc, 0.0, 1.0);
		view_far.xyz /= view_far.w;
		cloud_view_z = cloud_dist * abs(normalize(view_far.xyz).z);
	}
	bool is_sky_cloud = full_is_sky && (vc.volumetric_fog_enabled < 0.5 || cloud_view_z * vc.volumetric_fog_inv_length >= 1.0);
	scene.rgb = vc_composite_with_vfog(scene.rgb, cloud, uv, cloud_view_z, is_sky_cloud);
	imageStore(scene_color_io, px, scene);
#endif
}
#endif // !MODE_SKY_BAKED_GOD_RAYS
