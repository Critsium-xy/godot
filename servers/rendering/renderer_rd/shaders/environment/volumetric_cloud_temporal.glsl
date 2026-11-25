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

// Reversible Karis luma tonemap so variance clipping + temporal blend suppress HDR fireflies.
vec3 karis_tonemap(vec3 c) {
	return c / (1.0 + dot(max(c, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722)));
}

vec3 karis_untonemap(vec3 c) {
	return c / max(1.0 - dot(clamp(c, vec3(0.0), vec3(0.999)), vec3(0.2126, 0.7152, 0.0722)), 1e-4);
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

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(px, vc.render_size))) {
		return;
	}

	vec4 raw = texelFetch(raw_color_tex, px, 0);
	vec2 raw_depth = texelFetch(raw_depth_tex, px, 0).rg; // r = cloud_dist, g = scene_dist

	if (vc.history_valid < 0.5 || vc.temporal_blend <= 0.001) {
		imageStore(curr_history_color_out, px, raw);
		imageStore(curr_history_depth_out, px, vec4(raw_depth, 0.0, 0.0));
		return;
	}

	// Build 3x3 neighborhood mean & standard deviation in reversible Karis tonemap space (Variance Clipping).
	vec4 m1 = vec4(0.0);
	vec4 m2 = vec4(0.0);
	for (int dy = -1; dy <= 1; ++dy) {
		for (int dx = -1; dx <= 1; ++dx) {
			ivec2 n = clamp(px + ivec2(dx, dy), ivec2(0), vc.render_size - ivec2(1));
			vec4 s = texelFetch(raw_color_tex, n, 0);
			vec4 s_tm = vec4(karis_tonemap(s.rgb), s.a);
			m1 += s_tm;
			m2 += s_tm * s_tm;
		}
	}
	vec4 mean = m1 / 9.0;
	vec4 sigma = sqrt(max(m2 / 9.0 - mean * mean, vec4(0.0)));
	const float GAMMA = 1.5;
	vec4 box_min = max(mean - GAMMA * sigma, vec4(0.0));
	vec4 box_max = min(mean + GAMMA * sigma, vec4(0.9999, 0.9999, 0.9999, 1.0));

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

	// Sub-pixel Catmull-Rom history sampling + bilinear depth sampling.
	vec4 hist = sample_catmull_rom(prev_history_color_tex, prev_uv, vec2(vc.render_size));
	hist.a = clamp(hist.a, 0.0, 1.0);
	vec2 hist_depth = textureLod(prev_history_depth_tex, prev_uv, 0.0).rg;

	// Reject history across sharp geometry silhouettes (sky <-> foreground disocclusion).
	bool curr_is_sky = raw_depth.g > 150000.0;
	bool prev_is_sky = hist_depth.g > 150000.0;
	float rel_scene_diff = abs(raw_depth.g - hist_depth.g) / max(min(raw_depth.g, hist_depth.g), 10.0);
	if (curr_is_sky != prev_is_sky || (!curr_is_sky && rel_scene_diff > 0.15)) {
		imageStore(curr_history_color_out, px, raw);
		imageStore(curr_history_depth_out, px, vec4(raw_depth, 0.0, 0.0));
		return;
	}

	// Variance-clipped temporal accumulation in Karis tonemap space.
	vec4 raw_tm = vec4(karis_tonemap(raw.rgb), raw.a);
	vec4 hist_tm = vec4(karis_tonemap(hist.rgb), hist.a);
	vec4 clipped_hist = clamp(hist_tm, box_min, box_max);

	// Adaptive weight: slightly reduce history blend during fast screen motion to minimize lag.
	float motion_px = length((prev_uv - uv) * vec2(vc.render_size));
	float weight = vc.temporal_blend * mix(1.0, 0.78, clamp(motion_px / 8.0, 0.0, 1.0));

	vec4 resolved_tm = mix(raw_tm, clipped_hist, weight);
	vec4 resolved = vec4(karis_untonemap(resolved_tm.rgb), clamp(resolved_tm.a, 0.0, 1.0));
	vec2 resolved_depth = vec2(mix(raw_depth.r, hist_depth.r, weight), raw_depth.g);

	imageStore(curr_history_color_out, px, resolved);
	imageStore(curr_history_depth_out, px, vec4(resolved_depth, 0.0, 0.0));
}
