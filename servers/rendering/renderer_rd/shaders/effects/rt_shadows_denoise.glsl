#[compute]

#version 450

#VERSION_DEFINES

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

vec3 safe_normalize(vec3 v, vec3 fallback) {
	float len_sq = dot(v, v);
	return (len_sq > 1e-12) ? (v * inversesqrt(len_sq)) : fallback;
}

vec3 decode_view_normal(vec3 raw) {
	return safe_normalize(raw * 2.0 - 1.0, vec3(0.0, 0.0, 1.0));
}

#ifdef MODE_TEMPORAL

layout(set = 0, binding = 0) uniform sampler2D current_shadow;
layout(set = 0, binding = 1) uniform sampler2D history_shadow;
layout(set = 0, binding = 2) uniform sampler2D prev_moments_buffer;
layout(set = 0, binding = 3) uniform sampler2D depth_buffer;
layout(set = 0, binding = 4) uniform sampler2D normal_roughness_buffer;
layout(set = 0, binding = 5) uniform sampler2D prev_normal_depth_buffer;
layout(rgba16f, set = 0, binding = 6) uniform restrict writeonly image2D output_history;
layout(rg16f, set = 0, binding = 7) uniform restrict writeonly image2D output_moments;
layout(rgba16f, set = 0, binding = 8) uniform restrict writeonly image2D output_atrous_seed;

layout(set = 0, binding = 9, std140) uniform TemporalParams {
	mat4 inv_projection;
	mat4 reprojection; // prev_clip = reprojection * cur_clip
	mat4 prev_inv_projection;
	mat4 cam_transform;
	ivec2 screen_size;
	uint history_valid;
	float max_history_weight;
}
params;

vec3 reconstruct_view_pos(vec2 uv, float depth) {
	vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 v = params.inv_projection * clip;
	return v.xyz / v.w;
}

float linearize_prev_depth(float depth) {
	vec4 v = params.prev_inv_projection * vec4(0.0, 0.0, depth, 1.0);
	return abs(v.z / v.w);
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	float depth = texelFetch(depth_buffer, pixel_pos, 0).x;
	vec4 cur = texelFetch(current_shadow, pixel_pos, 0);
	float cur_lum = dot(cur.rgb, vec3(0.2126, 0.7152, 0.0722));

	if (depth <= 0.0) {
		imageStore(output_history, pixel_pos, vec4(1.0, 1.0, 1.0, 1.0));
		imageStore(output_moments, pixel_pos, vec4(1.0, 1.0, 0.0, 0.0));
		imageStore(output_atrous_seed, pixel_pos, vec4(1.0, 1.0, 1.0, 0.0));
		return;
	}

	vec2 inv_size = 1.0 / vec2(params.screen_size);
	vec2 uv = (vec2(pixel_pos) + 0.5) * inv_size;
	vec3 cur_view_pos = reconstruct_view_pos(uv, depth);
	vec3 cur_view_normal = decode_view_normal(texelFetch(normal_roughness_buffer, pixel_pos, 0).xyz);
	vec3 cur_world_normal = safe_normalize(mat3(params.cam_transform) * cur_view_normal, vec3(0.0, 1.0, 0.0));

	// 5x5 geometry-aware bilateral neighborhood moment estimation on current 1 SPP sample.
	// Using 25 geometry-filtered taps eliminates the frame-to-frame box jitter that plagues 3x3 clamping at 1 SPP.
	vec3 m1 = cur.rgb;
	vec3 m2 = cur.rgb * cur.rgb;
	float w_sum = 1.0;
	float plane_scale = max(abs(cur_view_pos.z) * 0.035, 0.015);

	for (int dy = -2; dy <= 2; dy++) {
		for (int dx = -2; dx <= 2; dx++) {
			if (dx == 0 && dy == 0) {
				continue;
			}
			ivec2 p = pixel_pos + ivec2(dx, dy);
			if (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, params.screen_size))) {
				continue;
			}
			float s_depth = texelFetch(depth_buffer, p, 0).x;
			if (s_depth <= 0.0) {
				continue;
			}
			vec3 s_view_normal = decode_view_normal(texelFetch(normal_roughness_buffer, p, 0).xyz);
			float n_dot = dot(cur_view_normal, s_view_normal);
			if (n_dot < 0.35) {
				continue;
			}
			vec3 s_view_pos = reconstruct_view_pos((vec2(p) + 0.5) * inv_size, s_depth);
			float plane_dist = abs(dot(s_view_pos - cur_view_pos, cur_view_normal));
			if (plane_dist > plane_scale) {
				continue;
			}

			vec3 c = texelFetch(current_shadow, p, 0).rgb;
			float w = exp(-plane_dist / max(plane_scale * 0.5, 0.005)) * (n_dot * n_dot);
			m1 += c * w;
			m2 += (c * c) * w;
			w_sum += w;
		}
	}

	vec3 spatial_mean = m1 / w_sum;
	vec3 spatial_var_rgb = max(m2 / w_sum - spatial_mean * spatial_mean, vec3(0.0));
	vec3 spatial_sigma = sqrt(spatial_var_rgb);
	float spatial_var = max(spatial_var_rgb.r, max(spatial_var_rgb.g, spatial_var_rgb.b));

	bool valid_hist = false;
	vec4 hist = vec4(0.0);
	vec2 prev_m = vec2(0.0);

	if (params.history_valid != 0u) {
		vec4 cur_clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
		vec4 prev_clip = params.reprojection * cur_clip;
		if (prev_clip.w > 1e-5) {
			vec3 prev_ndc = prev_clip.xyz / prev_clip.w;
			vec2 prev_uv = prev_ndc.xy * 0.5 + 0.5;
			if (all(greaterThanEqual(prev_uv, vec2(0.0))) && all(lessThanEqual(prev_uv, vec2(1.0))) && prev_ndc.z > 0.0 && prev_ndc.z <= 1.0) {
				float expected_prev_lin_z = linearize_prev_depth(prev_ndc.z);

				// Explicit 2x2 bilateral bilinear fetch: never mixes foreground & background across silhouettes.
				vec2 fc = prev_uv * vec2(params.screen_size) - 0.5;
				ivec2 base_p = ivec2(floor(fc));
				vec2 f = clamp(fc - vec2(base_p), vec2(0.0), vec2(1.0));

				float hw_sum = 0.0;
				for (int dy = 0; dy <= 1; dy++) {
					for (int dx = 0; dx <= 1; dx++) {
						ivec2 tp = clamp(base_p + ivec2(dx, dy), ivec2(0), params.screen_size - ivec2(1));
						vec4 prev_nd = texelFetch(prev_normal_depth_buffer, tp, 0);
						if (prev_nd.w <= 0.0) {
							continue;
						}
						float depth_diff = abs(expected_prev_lin_z - prev_nd.w) / max(expected_prev_lin_z, 0.05);
						if (depth_diff <= 0.06 && dot(cur_world_normal, prev_nd.xyz) >= 0.80) {
							float bw = ((dx == 0) ? (1.0 - f.x) : f.x) * ((dy == 0) ? (1.0 - f.y) : f.y);
							hist += texelFetch(history_shadow, tp, 0) * bw;
							prev_m += texelFetch(prev_moments_buffer, tp, 0).rg * bw;
							hw_sum += bw;
						}
					}
				}
				if (hw_sum > 1e-4) {
					float inv_hw = 1.0 / hw_sum;
					hist *= inv_hw;
					prev_m *= inv_hw;
					valid_hist = true;
				}
			}
		}
	}

	if (!valid_hist) {
		// Disoccluded or first frame: seed with bilateral spatial variance so À-Trous immediately denoises cleanly.
		imageStore(output_history, pixel_pos, vec4(cur.rgb, 1.0));
		imageStore(output_moments, pixel_pos, vec4(cur_lum, cur_lum * cur_lum, 0.0, 0.0));
		imageStore(output_atrous_seed, pixel_pos, vec4(spatial_mean, max(spatial_var, 0.04)));
		return;
	}

	float hist_len = max(hist.a, 1.0);
	// Relax clamping as history matures (2.0 -> 3.5 sigma) so stationary 1 SPP penumbras lock rock-solid,
	// and guard against variance collapse on steep normal-mapped bumps or thin features where w_sum is small.
	float clamp_gamma = mix(2.0, 3.5, clamp((hist_len - 1.0) / 10.0, 0.0, 1.0));
	float low_sample_pad = mix(0.35, 0.0, clamp((w_sum - 1.0) / 5.0, 0.0, 1.0));
	vec3 clamp_pad = spatial_sigma * clamp_gamma + vec3(0.03 + low_sample_pad);
	vec3 clamp_min = clamp(spatial_mean - clamp_pad, vec3(0.0), vec3(1.0));
	vec3 clamp_max = clamp(spatial_mean + clamp_pad, vec3(0.0), vec3(1.0));
	vec3 clamped_hist = clamp(hist.rgb, clamp_min, clamp_max);

	// Detect genuine shadow movement (history pulled far outside a well-populated 5x5 variance envelope).
	// Use soft history pulling so a single unlucky 1-SPP all-0/all-1 neighborhood frame at a narrow penumbra edge
	// cannot instantaneously wipe 20+ frames of converged shadow history, while moving shadows still snap within ~2 frames.
	float clamp_delta = length(hist.rgb - clamped_hist);
	float pull = 0.25;
	if (w_sum >= 6.0 && clamp_delta > 0.25) {
		hist_len = min(hist_len, 4.0);
		pull = 0.65;
	}
	vec3 guided_hist = mix(hist.rgb, clamped_hist, pull);

	float accum_count = min(hist_len + 1.0, params.max_history_weight);
	float alpha_color = 1.0 / accum_count;
	float alpha_moments = max(alpha_color, 0.05);

	vec3 result = mix(guided_hist, cur.rgb, alpha_color);
	vec2 moments = mix(prev_m, vec2(cur_lum, cur_lum * cur_lum), alpha_moments);

	float temporal_var = max(moments.y - moments.x * moments.x, 0.0);
	// Use spatial variance only during early accumulation (< 6 frames) before temporal moments converge,
	// so converged penumbras are never destabilized by frame-to-frame 1-SPP raw spatial variance spikes.
	float spatial_weight = clamp((6.0 - accum_count) / 5.0, 0.0, 1.0);
	float out_variance = max(temporal_var, spatial_var * spatial_weight);

	if (any(isnan(result)) || any(isinf(result))) {
		result = clamp(cur.rgb, vec3(0.0), vec3(1.0));
	}
	if (any(isnan(moments)) || any(isinf(moments)) || isnan(out_variance) || isinf(out_variance)) {
		moments = vec2(cur_lum, cur_lum * cur_lum);
		out_variance = 0.04;
	}

	imageStore(output_history, pixel_pos, vec4(result, accum_count));
	imageStore(output_moments, pixel_pos, vec4(moments.x, moments.y, 0.0, 0.0));
	imageStore(output_atrous_seed, pixel_pos, vec4(result, out_variance));
}

#endif // MODE_TEMPORAL

#ifdef MODE_STORE_GUIDES

layout(set = 0, binding = 0) uniform sampler2D depth_buffer;
layout(set = 0, binding = 1) uniform sampler2D normal_roughness_buffer;
layout(rgba16f, set = 0, binding = 2) uniform restrict writeonly image2D output_normal_depth;

layout(set = 0, binding = 3, std140) uniform GuideParams {
	mat4 inv_projection;
	mat4 cam_transform;
	ivec2 screen_size;
	uint pad0;
	uint pad1;
}
params;

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	float depth = texelFetch(depth_buffer, pixel_pos, 0).x;
	if (depth <= 0.0) {
		imageStore(output_normal_depth, pixel_pos, vec4(0.0));
		return;
	}

	vec4 v = params.inv_projection * vec4(0.0, 0.0, depth, 1.0);
	float lin_z = abs(v.z / v.w);
	vec3 view_n = decode_view_normal(texelFetch(normal_roughness_buffer, pixel_pos, 0).xyz);
	vec3 world_n = safe_normalize(mat3(params.cam_transform) * view_n, vec3(0.0, 1.0, 0.0));
	imageStore(output_normal_depth, pixel_pos, vec4(world_n, lin_z));
}

#endif // MODE_STORE_GUIDES

#ifdef MODE_ATROUS

layout(set = 0, binding = 0) uniform sampler2D input_shadow;
layout(set = 0, binding = 1) uniform sampler2D depth_buffer;
layout(set = 0, binding = 2) uniform sampler2D normal_roughness_buffer;
layout(rgba16f, set = 0, binding = 3) uniform restrict writeonly image2D output_shadow;

layout(set = 0, binding = 4, std140) uniform AtrousParams {
	mat4 inv_projection;
	ivec2 screen_size;
	int step_size;
	float phi_color;
}
params;

layout(push_constant, std430) uniform AtrousPassPC {
	int step_size;
	float phi_color;
	uint pass_flags;
	uint pad0;
}
pass_pc;

vec3 reconstruct_view_pos(vec2 uv, float depth) {
	vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 v = params.inv_projection * clip;
	return v.xyz / v.w;
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	vec4 center = texelFetch(input_shadow, pixel_pos, 0);
	float center_depth = texelFetch(depth_buffer, pixel_pos, 0).x;
	if (center_depth <= 0.0) {
		imageStore(output_shadow, pixel_pos, vec4(1.0, 1.0, 1.0, 0.0));
		return;
	}

	// 3x3 Gaussian pre-filter on variance (SVGF variance stabilization) so single noisy pixels never collapse variance.
	const float g_weights[3] = float[3](0.25, 0.125, 0.0625);
	float filtered_var = 0.0;
	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			ivec2 p = clamp(pixel_pos + ivec2(dx, dy), ivec2(0), params.screen_size - ivec2(1));
			float v = texelFetch(input_shadow, p, 0).a;
			filtered_var += v * g_weights[abs(dx) + abs(dy)];
		}
	}

	// Fast skip for uniform fully-lit or fully-occluded regions (zero variance -> crisp edges, zero wasted work).
	if (filtered_var < 1e-6) {
		imageStore(output_shadow, pixel_pos, vec4(center.rgb, 0.0));
		return;
	}

	vec2 inv_size = 1.0 / vec2(params.screen_size);
	vec3 center_pos = reconstruct_view_pos((vec2(pixel_pos) + 0.5) * inv_size, center_depth);
	vec3 center_n = decode_view_normal(texelFetch(normal_roughness_buffer, pixel_pos, 0).xyz);

	float plane_eps = max(abs(center_pos.z) * 0.025, 0.01);
	float phi_c = pass_pc.phi_color * sqrt(max(filtered_var, 0.0)) + 0.015;

	const float kernel[3] = float[3](1.0, 2.0 / 3.0, 1.0 / 6.0);

	vec3 sum_color = center.rgb;
	float sum_var = center.a;
	float weight_sum = 1.0;

	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			if (dx == 0 && dy == 0) {
				continue;
			}
			ivec2 p = pixel_pos + ivec2(dx, dy) * pass_pc.step_size;
			if (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, params.screen_size))) {
				continue;
			}

			float sample_depth = texelFetch(depth_buffer, p, 0).x;
			if (sample_depth <= 0.0) {
				continue;
			}

			vec3 sample_pos = reconstruct_view_pos((vec2(p) + 0.5) * inv_size, sample_depth);
			vec3 sample_n = decode_view_normal(texelFetch(normal_roughness_buffer, p, 0).xyz);
			vec4 sample_c = texelFetch(input_shadow, p, 0);

			// Point-to-plane distance weight: stays 1.0 across grazing flat floors/walls, drops sharply at object silhouettes.
			float plane_dist = abs(dot(sample_pos - center_pos, center_n));
			float w_z = exp(-plane_dist / plane_eps);
			float w_n = pow(max(dot(center_n, sample_n), 0.0), 12.0);
			float c_diff = length(center.rgb - sample_c.rgb);
			float w_c = exp(-c_diff / phi_c);

			float w = kernel[abs(dx)] * kernel[abs(dy)] * w_z * w_n * w_c;
			sum_color += sample_c.rgb * w;
			sum_var += sample_c.a * (w * w);
			weight_sum += w;
		}
	}

	float inv_w = 1.0 / max(weight_sum, 1e-5);
	vec3 filtered_color = sum_color * inv_w;
	float out_var = sum_var * (inv_w * inv_w);
	imageStore(output_shadow, pixel_pos, vec4(filtered_color, out_var));
}

#endif // MODE_ATROUS
