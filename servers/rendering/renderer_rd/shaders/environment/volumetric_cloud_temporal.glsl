#[compute]

#version 450

#VERSION_DEFINES

#include "volumetric_cloud_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 1) uniform sampler2D raw_color_tex;
layout(set = 0, binding = 2) uniform sampler2D raw_depth_tex;
layout(set = 0, binding = 3) uniform sampler2D prev_history_color_tex;
layout(set = 0, binding = 4) uniform sampler2D prev_history_depth_tex;
layout(rgba16f, set = 0, binding = 5) uniform restrict writeonly image2D curr_history_color_out;
layout(rg32f, set = 0, binding = 6) uniform restrict writeonly image2D curr_history_depth_out;
layout(set = 0, binding = 7) uniform sampler2D low_depth_tex;

// Reversible max-channel Reinhard/Karis tonemap: strictly maps [0, +inf) -> [0, 1) per channel
// so saturated HDR colors (fire, toxic glow, sunset) never clip at 0.999 during variance clipping.
vec3 karis_tonemap(vec3 c) {
	vec3 m = max(c, vec3(0.0));
	return m / (1.0 + max(m.r, max(m.g, m.b)));
}

vec3 karis_untonemap(vec3 c) {
	vec3 m = clamp(c, vec3(0.0), vec3(0.999));
	return m / max(1.0 - max(m.r, max(m.g, m.b)), 1e-4);
}

// 5-tap Catmull-Rom filter (Jimenez / Filmic SMAA) for sharp sub-pixel history sampling.
vec4 sample_catmull_rom(sampler2D tex, vec2 uv, vec2 tex_size) {
	vec2 pos = uv * tex_size;
	vec2 center = floor(pos - 0.5) + 0.5;
	vec2 f = pos - center;
	vec2 f2 = f * f;
	vec2 f3 = f2 * f;

	vec2 w0 = f2 - 0.5 * (f3 + f);
	vec2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;
	vec2 w3 = 0.5 * (f3 - f2);
	vec2 w2 = 1.0 - w0 - w1 - w3;

	vec2 w12 = w1 + w2;
	vec2 tc0 = (center - 1.0) / tex_size;
	vec2 tc3 = (center + 2.0) / tex_size;
	vec2 tc12 = (center + w2 / max(w12, vec2(1e-5))) / tex_size;

	vec4 res = vec4(0.0);
	res += textureLod(tex, vec2(tc12.x, tc0.y), 0.0) * (w12.x * w0.y);
	res += textureLod(tex, vec2(tc0.x, tc12.y), 0.0) * (w0.x * w12.y);
	res += textureLod(tex, vec2(tc12.x, tc12.y), 0.0) * (w12.x * w12.y);
	res += textureLod(tex, vec2(tc3.x, tc12.y), 0.0) * (w3.x * w12.y);
	res += textureLod(tex, vec2(tc12.x, tc3.y), 0.0) * (w12.x * w3.y);

	float wsum = (w12.x * w0.y) + (w0.x * w12.y) + (w12.x * w12.y) + (w3.x * w12.y) + (w12.x * w3.y);
	return max(res / max(wsum, 1e-5), vec4(0.0));
}

const float VC_SILHOUETTE_REL_DEPTH = 0.25;

bool vc_depth_same_side(float ref_dist, bool ref_is_sky, float other_dist, float rel_thresh) {
	bool other_is_sky = other_dist > VC_SKY_DIST_THRESHOLD;
	if (other_is_sky != ref_is_sky) {
		return false;
	}
	if (ref_is_sky) {
		return true;
	}
	float rel_d = abs(ref_dist - other_dist) / max(min(ref_dist, other_dist), 0.5);
	return rel_d <= rel_thresh;
}

void vc_accum_neighbor(ivec2 n, float ref_dist, bool ref_is_sky, inout vec4 m1, inout vec4 m2, inout float m_count, inout bool near_silhouette) {
	if (any(lessThan(n, ivec2(0))) || any(greaterThanEqual(n, vc.render_size))) {
		return;
	}
	float n_scene = texelFetch(raw_depth_tex, n, 0).g;
	if (!vc_depth_same_side(ref_dist, ref_is_sky, n_scene, VC_SILHOUETTE_REL_DEPTH)) {
		near_silhouette = true;
		return;
	}
	vec4 s = texelFetch(raw_color_tex, n, 0);
	vec4 s_tm = vec4(karis_tonemap(s.rgb), s.a);
	m1 += s_tm;
	m2 += s_tm * s_tm;
	m_count += 1.0;
}

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(px, vc.render_size))) {
		return;
	}

	bool checkerboard = vc.checkerboard_mode > 0u;
	bool rendered = !checkerboard || (((px.x + px.y) & 1) == int(vc.checkerboard_mode - 1u));

	vec4 raw;
	vec2 raw_depth;
	vec4 m1 = vec4(0.0);
	vec4 m2 = vec4(0.0);
	float m_count = 0.0;
	bool near_silhouette = false;

	if (rendered) {
		raw = texelFetch(raw_color_tex, px, 0);
		raw_depth = texelFetch(raw_depth_tex, px, 0).rg; // r = cloud_dist, g = scene_dist

		if (vc.history_valid < 0.5 || vc.temporal_blend <= 0.001) {
			imageStore(curr_history_color_out, px, raw);
			imageStore(curr_history_depth_out, px, vec4(raw_depth, 0.0, 0.0));
			return;
		}

		bool self_is_sky = raw_depth.g > VC_SKY_DIST_THRESHOLD;
		vec4 s0 = vec4(karis_tonemap(raw.rgb), raw.a);
		m1 += s0;
		m2 += s0 * s0;
		m_count += 1.0;

		if (checkerboard) {
			// Rendered neighbors only (same parity): 4 diagonals + 4 two-away axial pixels.
			const ivec2 CB_OFFS[8] = ivec2[](
					ivec2(-1, -1), ivec2(1, -1), ivec2(-1, 1), ivec2(1, 1),
					ivec2(-2, 0), ivec2(2, 0), ivec2(0, -2), ivec2(0, 2));
			for (int k = 0; k < 8; ++k) {
				vc_accum_neighbor(px + CB_OFFS[k], raw_depth.g, self_is_sky, m1, m2, m_count, near_silhouette);
			}
		} else {
			for (int dy = -1; dy <= 1; ++dy) {
				for (int dx = -1; dx <= 1; ++dx) {
					if (dx == 0 && dy == 0) {
						continue;
					}
					vc_accum_neighbor(px + ivec2(dx, dy), raw_depth.g, self_is_sky, m1, m2, m_count, near_silhouette);
				}
			}
		}
	} else {
		// Unrendered checkerboard pixel: reconstruct from rendered 4-edge neighbors on the same side
		// of the current-frame depth silhouette (using exact prepass low_depth_tex).
		float own_scene_dist = texelFetch(low_depth_tex, px, 0).r;
		bool own_is_sky = own_scene_dist > VC_SKY_DIST_THRESHOLD;

		const ivec2 EDGES[4] = ivec2[](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));
		vec3 sum_tm = vec3(0.0);
		float sum_a = 0.0;
		float cnt = 0.0;
		float nearest_cloud = own_scene_dist;

		for (int k = 0; k < 4; ++k) {
			ivec2 n = px + EDGES[k];
			if (any(lessThan(n, ivec2(0))) || any(greaterThanEqual(n, vc.render_size))) {
				continue;
			}
			vec2 n_depth = texelFetch(raw_depth_tex, n, 0).rg;
			if (!vc_depth_same_side(own_scene_dist, own_is_sky, n_depth.g, 0.20)) {
				near_silhouette = true;
				continue;
			}
			vec4 c = texelFetch(raw_color_tex, n, 0);
			vec4 s_tm = vec4(karis_tonemap(c.rgb), c.a);
			m1 += s_tm;
			m2 += s_tm * s_tm;
			m_count += 1.0;

			sum_tm += s_tm.rgb;
			sum_a += s_tm.a;
			cnt += 1.0;
			nearest_cloud = min(nearest_cloud, n_depth.r);
		}

		if (cnt > 0.0) {
			raw = vec4(karis_untonemap(sum_tm / cnt), clamp(sum_a / cnt, 0.0, 1.0));
		} else {
			// All 4 edge neighbors lie across a silhouette boundary: stay transparent rather than bleeding across.
			raw = vec4(0.0, 0.0, 0.0, 1.0);
		}
		raw_depth = vec2(nearest_cloud, own_scene_dist);

		if (vc.history_valid < 0.5 || vc.temporal_blend <= 0.001) {
			imageStore(curr_history_color_out, px, raw);
			imageStore(curr_history_depth_out, px, vec4(raw_depth, 0.0, 0.0));
			return;
		}

		// Expand variance box with same-side knight's-move rendered pixels so rendered & unrendered
		// pixels share matching spatial footprints without pulling cross-silhouette HDR clouds.
		const ivec2 KNIGHTS[8] = ivec2[](
				ivec2(-2, -1), ivec2(2, -1), ivec2(-2, 1), ivec2(2, 1),
				ivec2(-1, -2), ivec2(1, -2), ivec2(-1, 2), ivec2(1, 2));
		for (int k = 0; k < 8; ++k) {
			vc_accum_neighbor(px + KNIGHTS[k], own_scene_dist, own_is_sky, m1, m2, m_count, near_silhouette);
		}
		if (m_count < 0.5) {
			vec4 s_tm = vec4(karis_tonemap(raw.rgb), raw.a);
			m1 = s_tm;
			m2 = s_tm * s_tm;
			m_count = 1.0;
		}
	}

	float inv_cnt = 1.0 / max(m_count, 1.0);
	vec4 mean = m1 * inv_cnt;
	vec4 sigma = sqrt(max(m2 * inv_cnt - mean * mean, vec4(0.0)));
	float gamma = (vc.local_volume_quality.w > 0u) ? clamp(float(vc.local_volume_quality.w) * 0.001, 0.5, 3.0) : 1.5;
	vec4 box_min = max(mean - gamma * sigma, vec4(0.0));
	vec4 box_max = min(mean + gamma * sigma, vec4(0.9999, 0.9999, 0.9999, 1.0));

	// Reproject world-space cloud anchor point using EXACT prev_view_proj (no double translation!).
	vec2 uv = (vec2(px) + 0.5) / vec2(vc.render_size);
	vec2 ndc = uv * 2.0 - 1.0;
	vec4 view_far = vc.inv_projection * vec4(ndc, 0.0, 1.0);
	view_far.xyz /= view_far.w;
	vec3 rd = normalize(mat3(vc.cam_transform) * normalize(view_far.xyz));

	float anchor_dist = max(raw_depth.r, 1.0);
	vec3 world_pos = vc.cam_pos + rd * anchor_dist;
	vec4 prev_clip = vc.prev_view_proj * vec4(world_pos, 1.0);

	if (prev_clip.w <= 1e-5) {
		imageStore(curr_history_color_out, px, raw);
		imageStore(curr_history_depth_out, px, vec4(raw_depth, 0.0, 0.0));
		return;
	}

	vec2 prev_uv = (prev_clip.xy / prev_clip.w) * 0.5 + 0.5;
	if (any(lessThan(prev_uv, vec2(0.0))) || any(greaterThan(prev_uv, vec2(1.0)))) {
		imageStore(curr_history_color_out, px, raw);
		imageStore(curr_history_depth_out, px, vec4(raw_depth, 0.0, 0.0));
		return;
	}

	// Sub-pixel Catmull-Rom history sampling in smooth interiors; point-fetch near silhouettes so
	// Catmull-Rom's 4x4 footprint and negative lobes never bleed bright sky clouds into foreground edges.
	vec4 hist;
	vec2 hist_depth;
	if (near_silhouette) {
		ivec2 prev_px = clamp(ivec2(prev_uv * vec2(vc.render_size)), ivec2(0), vc.render_size - ivec2(1));
		hist = texelFetch(prev_history_color_tex, prev_px, 0);
		hist_depth = texelFetch(prev_history_depth_tex, prev_px, 0).rg;
	} else {
		hist = sample_catmull_rom(prev_history_color_tex, prev_uv, vec2(vc.render_size));
		hist_depth = textureLod(prev_history_depth_tex, prev_uv, 0.0).rg;
	}
	hist.a = clamp(hist.a, 0.0, 1.0);

	// Reject history across sharp geometry silhouettes (sky <-> foreground disocclusion).
	if (!vc_depth_same_side(raw_depth.g, raw_depth.g > VC_SKY_DIST_THRESHOLD, hist_depth.g, 0.15)) {
		imageStore(curr_history_color_out, px, raw);
		imageStore(curr_history_depth_out, px, vec4(raw_depth, 0.0, 0.0));
		return;
	}

	// Variance-clipped temporal accumulation in Karis tonemap space.
	vec4 raw_tm = vec4(karis_tonemap(raw.rgb), raw.a);
	vec4 hist_tm = vec4(karis_tonemap(hist.rgb), hist.a);
	vec4 clipped_hist = clamp(hist_tm, box_min, box_max);

	// Adaptive weight: slightly reduce history blend during fast screen motion to minimize lag.
	// Unrendered checkerboard pixels retain more history so they do not oscillate at half frame rate.
	float motion_px = length((prev_uv - uv) * vec2(vc.render_size));
	float weight = vc.temporal_blend * mix(1.0, 0.78, clamp(motion_px / 8.0, 0.0, 1.0));
	if (!rendered) {
		weight = mix(weight, 0.96, 0.65);
	}

	vec4 resolved_tm = mix(raw_tm, clipped_hist, weight);
	vec4 resolved = vec4(karis_untonemap(resolved_tm.rgb), clamp(resolved_tm.a, 0.0, 1.0));
	vec2 resolved_depth = vec2(mix(raw_depth.r, hist_depth.r, weight), raw_depth.g);

	imageStore(curr_history_color_out, px, resolved);
	imageStore(curr_history_depth_out, px, vec4(resolved_depth, 0.0, 0.0));
}
