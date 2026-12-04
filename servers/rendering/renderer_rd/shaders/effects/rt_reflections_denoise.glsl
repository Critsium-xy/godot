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

float decode_roughness(float raw_w) {
	float r = raw_w;
	if (r > 0.5) {
		r = 1.0 - r;
	}
	return clamp(r / (127.0 / 255.0), 0.0, 1.0);
}

float rt_luma(vec3 c) {
	return dot(max(c, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));
}

float rt_max3(vec3 c) {
	return max(c.r, max(c.g, c.b));
}

// Max3 Reinhard preserves hue and maps [0, inf)^3 strictly into [0, 1)^3 so saturated blue/red never clip.
vec3 rt_compress(vec3 c) {
	vec3 safe_c = max(c, vec3(0.0));
	return safe_c / (1.0 + rt_max3(safe_c));
}

vec3 rt_decompress(vec3 c) {
	vec3 safe_c = max(c, vec3(0.0));
	return safe_c / max(1.0 - rt_max3(safe_c), 1e-3);
}

#ifdef MODE_TEMPORAL

layout(set = 0, binding = 0) uniform sampler2D current_refl;
layout(set = 0, binding = 1) uniform sampler2D current_hit_dist;
layout(set = 0, binding = 2) uniform sampler2D history_refl;
layout(set = 0, binding = 3) uniform sampler2D prev_moments_buffer;
layout(set = 0, binding = 4) uniform sampler2D depth_buffer;
layout(set = 0, binding = 5) uniform sampler2D normal_roughness_buffer;
layout(set = 0, binding = 6) uniform sampler2D prev_guides_buffer;
layout(rgba16f, set = 0, binding = 7) uniform restrict writeonly image2D output_history;
layout(rg16f, set = 0, binding = 8) uniform restrict writeonly image2D output_moments;
layout(rgba16f, set = 0, binding = 9) uniform restrict writeonly image2D output_atrous_seed;

layout(set = 0, binding = 10, std140) uniform TemporalParams {
	mat4 inv_projection;
	mat4 reprojection; // surface: prev_clip = reprojection * cur_clip
	mat4 prev_view_proj; // virtual hit: prev_clip = prev_view_proj * vec4(virtual_world_pos, 1.0)
	mat4 prev_inv_projection;
	mat4 cam_transform;
	ivec2 trace_size;
	ivec2 full_size;
	uint history_valid;
	float max_history_weight;
	uint half_res;
	uint pad0;
}
params;

ivec2 to_full_pixel(ivec2 p) {
	ivec2 fp = (params.half_res != 0u) ? (p * 2) : p;
	return clamp(fp, ivec2(0), params.full_size - ivec2(1));
}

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
	if (any(greaterThanEqual(pixel_pos, params.trace_size))) {
		return;
	}

	ivec2 full_pixel = to_full_pixel(pixel_pos);
	float depth = texelFetch(depth_buffer, full_pixel, 0).x;
	vec4 cur = texelFetch(current_refl, pixel_pos, 0);

	if (depth <= 0.0 || cur.a <= 0.001) {
		imageStore(output_history, pixel_pos, vec4(0.0));
		imageStore(output_moments, pixel_pos, vec4(0.0));
		// Negative variance sentinel marks untraced/occluded pixels so À-Trous never bleeds black halos into visible water/surfaces.
		imageStore(output_atrous_seed, pixel_pos, vec4(0.0, 0.0, 0.0, -1.0));
		return;
	}

	vec4 nr_raw = texelFetch(normal_roughness_buffer, full_pixel, 0);
	float cur_roughness = decode_roughness(nr_raw.w);
	vec3 cur_comp = rt_compress(cur.rgb);
	float cur_lum = rt_luma(cur_comp);

	// Mirror fast-path: full-res exact mirror rays have zero Monte Carlo variance.
	// In half-res mode, keep light temporal stabilization to prevent 2x2 normal-map shimmering.
	if (cur_roughness < 0.02 && params.half_res == 0u) {
		imageStore(output_history, pixel_pos, vec4(cur.rgb, 1.0));
		imageStore(output_moments, pixel_pos, vec4(cur_lum, cur_lum * cur_lum, 0.0, 0.0));
		imageStore(output_atrous_seed, pixel_pos, vec4(cur.rgb, 0.0));
		return;
	}

	vec2 inv_full = 1.0 / vec2(params.full_size);
	vec2 uv = (vec2(full_pixel) + 0.5) * inv_full;
	vec3 cur_view_pos = reconstruct_view_pos(uv, depth);
	vec3 cur_view_normal = decode_view_normal(nr_raw.xyz);
	vec3 cur_world_normal = safe_normalize(mat3(params.cam_transform) * cur_view_normal, vec3(0.0, 1.0, 0.0));
	vec3 cur_world_pos = (params.cam_transform * vec4(cur_view_pos, 1.0)).xyz;

	// 5x5 geometry & roughness-aware bilateral neighborhood moment estimation in Reinhard-compressed space.
	vec3 m1 = cur_comp;
	vec3 m2 = cur_comp * cur_comp;
	float w_sum = 1.0;
	float plane_scale = max(abs(cur_view_pos.z) * 0.04, 0.02);

	for (int dy = -2; dy <= 2; dy++) {
		for (int dx = -2; dx <= 2; dx++) {
			if (dx == 0 && dy == 0) {
				continue;
			}
			ivec2 p = pixel_pos + ivec2(dx, dy);
			if (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, params.trace_size))) {
				continue;
			}
			ivec2 fp = to_full_pixel(p);
			float s_depth = texelFetch(depth_buffer, fp, 0).x;
			if (s_depth <= 0.0) {
				continue;
			}
			vec4 s_nr = texelFetch(normal_roughness_buffer, fp, 0);
			float s_rough = decode_roughness(s_nr.w);
			if (abs(cur_roughness - s_rough) > 0.22) {
				continue;
			}
			vec3 s_view_normal = decode_view_normal(s_nr.xyz);
			float min_ndot = mix(0.85, 0.72, smoothstep(0.04, 0.35, cur_roughness));
			if (dot(cur_view_normal, s_view_normal) < min_ndot) {
				continue;
			}
			vec3 s_view_pos = reconstruct_view_pos((vec2(fp) + 0.5) * inv_full, s_depth);
			float plane_dist = abs(dot(s_view_pos - cur_view_pos, cur_view_normal));
			if (plane_dist > plane_scale) {
				continue;
			}

			vec4 s_refl = texelFetch(current_refl, p, 0);
			if (s_refl.a <= 0.001) {
				continue;
			}

			vec3 c = rt_compress(s_refl.rgb);
			float w = exp(-plane_dist / max(plane_scale * 0.5, 0.005)) * exp(-abs(cur_roughness - s_rough) * 12.0);
			m1 += c * w;
			m2 += (c * c) * w;
			w_sum += w;
		}
	}

	vec3 spatial_mean_comp = m1 / w_sum;
	vec3 spatial_var_rgb = max(m2 / w_sum - spatial_mean_comp * spatial_mean_comp, vec3(0.0));
	vec3 spatial_sigma = sqrt(spatial_var_rgb);
	float spatial_var = max(spatial_var_rgb.r, max(spatial_var_rgb.g, spatial_var_rgb.b));

	bool valid_hist = false;
	vec4 hist = vec4(0.0);
	vec2 prev_m = vec2(0.0);

	if (params.history_valid != 0u) {
		float hit_dist = texelFetch(current_hit_dist, pixel_pos, 0).x;

		// 1. Try virtual reflection hit-point reprojection with explicit 2x2 bilateral fetch (zero silhouette bleed, zero half-res drift).
		if (cur_roughness < 0.35 && hit_dist > 0.05) {
			vec3 cam_pos = params.cam_transform[3].xyz;
			vec3 view_dir = safe_normalize(cur_world_pos - cam_pos, vec3(0.0, 0.0, -1.0));
			vec3 virt_world_pos = cur_world_pos + view_dir * hit_dist;
			vec4 virt_clip = params.prev_view_proj * vec4(virt_world_pos, 1.0);
			if (virt_clip.w > 1e-5) {
				vec3 virt_ndc = virt_clip.xyz / virt_clip.w;
				vec2 virt_uv = virt_ndc.xy * 0.5 + 0.5;
				if (all(greaterThanEqual(virt_uv, vec2(0.0))) && all(lessThanEqual(virt_uv, vec2(1.0)))) {
					vec4 surf_clip = params.reprojection * vec4(uv * 2.0 - 1.0, depth, 1.0);
					float expected_surf_z = (surf_clip.w > 1e-5) ? linearize_prev_depth(surf_clip.z / surf_clip.w) : abs(cur_view_pos.z);
					vec2 fc = (params.half_res != 0u) ? ((virt_uv * vec2(params.full_size) - 0.5) * 0.5) : (virt_uv * vec2(params.full_size) - 0.5);
					ivec2 base_p = ivec2(floor(fc));
					vec2 f = clamp(fc - vec2(base_p), vec2(0.0), vec2(1.0));

					float hw_sum = 0.0;
					for (int dy = 0; dy <= 1; dy++) {
						for (int dx = 0; dx <= 1; dx++) {
							ivec2 tp = clamp(base_p + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
							vec4 prev_nd = texelFetch(prev_guides_buffer, tp, 0);
							if (prev_nd.w <= 0.0) {
								continue;
							}
							vec4 h_sample = texelFetch(history_refl, tp, 0);
							if (h_sample.a <= 0.0) {
								continue;
							}
							float depth_diff = abs(expected_surf_z - prev_nd.w) / max(expected_surf_z, 0.05);
							if (depth_diff <= 0.10 && dot(cur_world_normal, prev_nd.xyz) >= 0.90) {
								float bw = ((dx == 0) ? (1.0 - f.x) : f.x) * ((dy == 0) ? (1.0 - f.y) : f.y);
								hist += h_sample * bw;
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

		// 2. Fall back to standard surface reprojection with explicit 2x2 bilateral fetch.
		if (!valid_hist) {
			vec4 cur_clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
			vec4 prev_clip = params.reprojection * cur_clip;
			if (prev_clip.w > 1e-5) {
				vec3 prev_ndc = prev_clip.xyz / prev_clip.w;
				vec2 surf_uv = prev_ndc.xy * 0.5 + 0.5;
				if (all(greaterThanEqual(surf_uv, vec2(0.0))) && all(lessThanEqual(surf_uv, vec2(1.0))) && prev_ndc.z > 0.0 && prev_ndc.z <= 1.0) {
					float expected_prev_lin_z = linearize_prev_depth(prev_ndc.z);
					vec2 fc = (params.half_res != 0u) ? ((surf_uv * vec2(params.full_size) - 0.5) * 0.5) : (surf_uv * vec2(params.full_size) - 0.5);
					ivec2 base_p = ivec2(floor(fc));
					vec2 f = clamp(fc - vec2(base_p), vec2(0.0), vec2(1.0));

					float hw_sum = 0.0;
					for (int dy = 0; dy <= 1; dy++) {
						for (int dx = 0; dx <= 1; dx++) {
							ivec2 tp = clamp(base_p + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
							vec4 prev_nd = texelFetch(prev_guides_buffer, tp, 0);
							if (prev_nd.w <= 0.0) {
								continue;
							}
							vec4 h_sample = texelFetch(history_refl, tp, 0);
							if (h_sample.a <= 0.0) {
								continue;
							}
							float depth_diff = abs(expected_prev_lin_z - prev_nd.w) / max(expected_prev_lin_z, 0.05);
							if (depth_diff <= 0.06 && dot(cur_world_normal, prev_nd.xyz) >= 0.85) {
								float bw = ((dx == 0) ? (1.0 - f.x) : f.x) * ((dy == 0) ? (1.0 - f.y) : f.y);
								hist += h_sample * bw;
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
	}

	if (!valid_hist) {
		vec3 seed_rgb = rt_decompress(spatial_mean_comp);
		imageStore(output_history, pixel_pos, vec4(cur.rgb, 1.0));
		imageStore(output_moments, pixel_pos, vec4(cur_lum, cur_lum * cur_lum, 0.0, 0.0));
		imageStore(output_atrous_seed, pixel_pos, vec4(seed_rgb, max(spatial_var, 0.02)));
		return;
	}

	float hist_len = max(hist.a, 1.0);
	float clamp_gamma = mix(1.5, 2.75, clamp((hist_len - 1.0) / 8.0, 0.0, 1.0));
	vec3 hist_comp = rt_compress(hist.rgb);
	vec3 clamp_pad = spatial_sigma * clamp_gamma + vec3(0.025);
	vec3 clamp_min = max(spatial_mean_comp - clamp_pad, vec3(0.0));
	vec3 clamp_max = min(spatial_mean_comp + clamp_pad, vec3(0.999));
	vec3 clamped_hist_comp = clamp(hist_comp, clamp_min, clamp_max);

	float clamp_delta = length(hist_comp - clamped_hist_comp);
	if (clamp_delta > 0.20) {
		hist_len = min(hist_len, 6.0);
	}

	// Adapt max history with roughness: smooth mirrors stay responsive while glossy/rough surfaces converge cleanly.
	float rough_cap = mix(12.0, params.max_history_weight, smoothstep(0.02, 0.30, cur_roughness));
	float accum_count = min(hist_len + 1.0, rough_cap);
	float alpha_color = 1.0 / accum_count;
	float alpha_moments = max(alpha_color, 0.14);

	// Blend in Reinhard-compressed space to prevent bright fireflies from skewing temporal convergence.
	vec3 blended_comp = mix(clamped_hist_comp, cur_comp, alpha_color);
	vec3 result = rt_decompress(blended_comp);
	vec2 moments = mix(prev_m, vec2(cur_lum, cur_lum * cur_lum), alpha_moments);

	float temporal_var = max(moments.y - moments.x * moments.x, 0.0);
	float spatial_weight = clamp((8.0 - accum_count) / 7.0, 0.25, 1.0);
	float out_variance = max(temporal_var, spatial_var * spatial_weight);

	if (any(isnan(result)) || any(isinf(result))) {
		result = vec3(0.0);
	}
	if (any(isnan(moments)) || any(isinf(moments)) || isnan(out_variance) || isinf(out_variance)) {
		moments = vec2(0.0);
		out_variance = 0.02;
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
	ivec2 trace_size;
	ivec2 full_size;
	uint half_res;
	uint pad0;
	uint pad1;
	uint pad2;
}
params;

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.trace_size))) {
		return;
	}

	ivec2 full_pixel = clamp((params.half_res != 0u) ? (pixel_pos * 2) : pixel_pos, ivec2(0), params.full_size - ivec2(1));
	float depth = texelFetch(depth_buffer, full_pixel, 0).x;
	if (depth <= 0.0) {
		imageStore(output_normal_depth, pixel_pos, vec4(0.0));
		return;
	}

	vec4 v = params.inv_projection * vec4(0.0, 0.0, depth, 1.0);
	float lin_z = abs(v.z / v.w);
	vec3 view_n = decode_view_normal(texelFetch(normal_roughness_buffer, full_pixel, 0).xyz);
	vec3 world_n = safe_normalize(mat3(params.cam_transform) * view_n, vec3(0.0, 1.0, 0.0));
	imageStore(output_normal_depth, pixel_pos, vec4(world_n, lin_z));
}

#endif // MODE_STORE_GUIDES

#ifdef MODE_ATROUS

layout(set = 0, binding = 0) uniform sampler2D input_refl;
layout(set = 0, binding = 1) uniform sampler2D depth_buffer;
layout(set = 0, binding = 2) uniform sampler2D normal_roughness_buffer;
layout(rgba16f, set = 0, binding = 3) uniform restrict writeonly image2D output_refl;

layout(set = 0, binding = 4, std140) uniform AtrousParams {
	mat4 inv_projection;
	ivec2 trace_size;
	ivec2 full_size;
	int step_size;
	float phi_color;
	float max_roughness;
	uint flags; // bit 1: half_res
}
params;

layout(push_constant, std430) uniform AtrousPassPC {
	int step_size;
	float phi_color;
	uint pass_flags; // bit 0: is_final_pass
	uint pad0;
}
pass_pc;

ivec2 to_full_pixel(ivec2 p) {
	ivec2 fp = bool(params.flags & 2u) ? (p * 2) : p;
	return clamp(fp, ivec2(0), params.full_size - ivec2(1));
}

vec3 reconstruct_view_pos(vec2 uv, float depth) {
	vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 v = params.inv_projection * clip;
	return v.xyz / v.w;
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.trace_size))) {
		return;
	}

	bool is_final = bool(pass_pc.pass_flags & 1u);
	ivec2 full_pixel = to_full_pixel(pixel_pos);
	float center_depth = texelFetch(depth_buffer, full_pixel, 0).x;
	if (center_depth <= 0.0) {
		imageStore(output_refl, pixel_pos, vec4(0.0, 0.0, 0.0, is_final ? 0.0 : -1.0));
		return;
	}

	vec4 center_nr = texelFetch(normal_roughness_buffer, full_pixel, 0);
	float center_rough = decode_roughness(center_nr.w);
	float fade_start = max(params.max_roughness - 0.12, 0.0);
	float coverage = 1.0 - smoothstep(fade_start, params.max_roughness, center_rough);

	if (coverage <= 0.001) {
		imageStore(output_refl, pixel_pos, vec4(0.0, 0.0, 0.0, is_final ? 0.0 : -1.0));
		return;
	}

	vec4 center = texelFetch(input_refl, pixel_pos, 0);
	if (center.a < 0.0) {
		// Untraced or occluded selective-reflection pixel: preserve sentinel and keep zero alpha on final pass.
		imageStore(output_refl, pixel_pos, vec4(0.0, 0.0, 0.0, is_final ? 0.0 : -1.0));
		return;
	}

	// Bypass spatial filter for true mirrors (zero blur). Output premultiplied RGB on final pass.
	if (center_rough < 0.02) {
		imageStore(output_refl, pixel_pos, vec4(is_final ? (center.rgb * coverage) : center.rgb, is_final ? coverage : 0.0));
		return;
	}

	// 3x3 Gaussian pre-filter on variance (SVGF variance stabilization), skipping invalid sentinel pixels.
	const float g_weights[3] = float[3](0.25, 0.125, 0.0625);
	float filtered_var = 0.0;
	float g_sum = 0.0;
	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			ivec2 p = clamp(pixel_pos + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
			float v = texelFetch(input_refl, p, 0).a;
			if (v >= 0.0) {
				float gw = g_weights[abs(dx) + abs(dy)];
				filtered_var += v * gw;
				g_sum += gw;
			}
		}
	}
	filtered_var = (g_sum > 1e-5) ? (filtered_var / g_sum) : 0.0;

	if (filtered_var < 1e-5) {
		imageStore(output_refl, pixel_pos, vec4(is_final ? (center.rgb * coverage) : center.rgb, is_final ? coverage : 0.0));
		return;
	}

	vec2 inv_full = 1.0 / vec2(params.full_size);
	vec3 center_pos = reconstruct_view_pos((vec2(full_pixel) + 0.5) * inv_full, center_depth);
	vec3 center_n = decode_view_normal(center_nr.xyz);
	vec3 center_comp = rt_compress(center.rgb);

	float plane_eps = max(abs(center_pos.z) * 0.025, 0.012);
	// Scale color stopping and normal tightness with roughness so normal-mapped rough/glossy floors denoise cleanly.
	float rough_phi_scale = mix(0.75, 1.6, smoothstep(0.02, 0.45, center_rough));
	float normal_pow = mix(24.0, 6.0, smoothstep(0.02, 0.45, center_rough));
	float phi_c = pass_pc.phi_color * rough_phi_scale * sqrt(max(filtered_var, 0.0)) + 0.025;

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
			if (any(lessThan(p, ivec2(0))) || any(greaterThanEqual(p, params.trace_size))) {
				continue;
			}

			vec4 sample_c = texelFetch(input_refl, p, 0);
			if (sample_c.a < 0.0) {
				continue;
			}

			ivec2 fp = to_full_pixel(p);
			float sample_depth = texelFetch(depth_buffer, fp, 0).x;
			if (sample_depth <= 0.0) {
				continue;
			}

			vec4 sample_nr = texelFetch(normal_roughness_buffer, fp, 0);
			float sample_rough = decode_roughness(sample_nr.w);
			if (sample_rough >= params.max_roughness) {
				continue;
			}

			vec3 sample_pos = reconstruct_view_pos((vec2(fp) + 0.5) * inv_full, sample_depth);
			vec3 sample_n = decode_view_normal(sample_nr.xyz);

			float plane_dist = abs(dot(sample_pos - center_pos, center_n));
			float w_z = exp(-plane_dist / plane_eps);
			float w_n = pow(max(dot(center_n, sample_n), 0.0), normal_pow);
			float w_r = exp(-abs(center_rough - sample_rough) * 10.0);
			float c_diff = length(center_comp - rt_compress(sample_c.rgb));
			float w_c = exp(-c_diff / phi_c);

			float w = kernel[abs(dx)] * kernel[abs(dy)] * w_z * w_n * w_r * w_c;
			sum_color += sample_c.rgb * w;
			sum_var += sample_c.a * (w * w);
			weight_sum += w;
		}
	}

	float inv_w = 1.0 / max(weight_sum, 1e-5);
	vec3 filtered_color = sum_color * inv_w;
	float out_var = sum_var * (inv_w * inv_w);
	imageStore(output_refl, pixel_pos, vec4(is_final ? (filtered_color * coverage) : filtered_color, is_final ? coverage : out_var));
}

#endif // MODE_ATROUS

#ifdef MODE_UPSAMPLE

layout(set = 0, binding = 0) uniform sampler2D input_refl;
layout(set = 0, binding = 1) uniform sampler2D depth_buffer;
layout(set = 0, binding = 2) uniform sampler2D normal_roughness_buffer;
layout(rgba16f, set = 0, binding = 3) uniform restrict writeonly image2D output_refl;

layout(set = 0, binding = 4, std140) uniform UpsampleParams {
	mat4 inv_projection;
	ivec2 trace_size;
	ivec2 full_size;
	float max_roughness;
	float pad0;
	float pad1;
	float pad2;
}
params;

vec3 reconstruct_view_pos(vec2 uv, float depth) {
	vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 v = params.inv_projection * clip;
	return v.xyz / v.w;
}

void main() {
	ivec2 full_px = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(full_px, params.full_size))) {
		return;
	}

	float center_depth = texelFetch(depth_buffer, full_px, 0).x;
	if (center_depth <= 0.0) {
		imageStore(output_refl, full_px, vec4(0.0));
		return;
	}

	vec4 center_nr = texelFetch(normal_roughness_buffer, full_px, 0);
	float center_rough = decode_roughness(center_nr.w);
	float fade_start = max(params.max_roughness - 0.12, 0.0);
	float coverage = 1.0 - smoothstep(fade_start, params.max_roughness, center_rough);
	if (coverage <= 0.001) {
		imageStore(output_refl, full_px, vec4(0.0));
		return;
	}

	vec2 inv_full = 1.0 / vec2(params.full_size);
	vec3 center_pos = reconstruct_view_pos((vec2(full_px) + 0.5) * inv_full, center_depth);
	vec3 center_n = decode_view_normal(center_nr.xyz);
	float plane_eps = max(abs(center_pos.z) * 0.02, 0.008);
	float normal_pow = mix(48.0, 12.0, smoothstep(0.04, 0.5, center_rough));

	// Half-res texel p corresponds to full-res pixel p * 2.
	vec2 half_coord = vec2(full_px) * 0.5;
	ivec2 base_p = ivec2(floor(half_coord));
	vec2 f = clamp(half_coord - vec2(base_p), vec2(0.0), vec2(1.0));

	vec3 sum_rad = vec3(0.0);
	float w_sum = 0.0;

	for (int dy = 0; dy <= 1; dy++) {
		for (int dx = 0; dx <= 1; dx++) {
			ivec2 tp = clamp(base_p + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
			vec4 s_refl = texelFetch(input_refl, tp, 0);
			if (s_refl.a <= 0.001) {
				continue;
			}

			ivec2 s_fp = clamp(tp * 2, ivec2(0), params.full_size - ivec2(1));
			float s_depth = texelFetch(depth_buffer, s_fp, 0).x;
			if (s_depth <= 0.0) {
				continue;
			}

			vec4 s_nr = texelFetch(normal_roughness_buffer, s_fp, 0);
			float s_rough = decode_roughness(s_nr.w);
			vec3 s_n = decode_view_normal(s_nr.xyz);
			vec3 s_pos = reconstruct_view_pos((vec2(s_fp) + 0.5) * inv_full, s_depth);

			float plane_dist = abs(dot(s_pos - center_pos, center_n));
			float w_z = exp(-plane_dist / plane_eps);
			float w_n = pow(max(dot(center_n, s_n), 0.0), normal_pow);
			float w_r = exp(-abs(center_rough - s_rough) * 16.0);
			float w_bi = ((dx == 0) ? (1.0 - f.x) : f.x) * ((dy == 0) ? (1.0 - f.y) : f.y);
			float w = max(w_bi, 0.05) * w_z * w_n * w_r;

			vec3 s_rad = s_refl.rgb / max(s_refl.a, 1e-4);
			sum_rad += s_rad * w;
			w_sum += w;
		}
	}

	// Fallback to 3x3 half-res neighborhood on razor-thin contact seams where all 2x2 taps landed on rough foreground geometry.
	if (w_sum <= 1e-4) {
		for (int dy = -1; dy <= 1; dy++) {
			for (int dx = -1; dx <= 1; dx++) {
				ivec2 tp = clamp(base_p + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
				vec4 s_refl = texelFetch(input_refl, tp, 0);
				if (s_refl.a <= 0.001) {
					continue;
				}
				ivec2 s_fp = clamp(tp * 2, ivec2(0), params.full_size - ivec2(1));
				float s_depth = texelFetch(depth_buffer, s_fp, 0).x;
				if (s_depth <= 0.0) {
					continue;
				}
				vec4 s_nr = texelFetch(normal_roughness_buffer, s_fp, 0);
				vec3 s_n = decode_view_normal(s_nr.xyz);
				vec3 s_pos = reconstruct_view_pos((vec2(s_fp) + 0.5) * inv_full, s_depth);
				float plane_dist = abs(dot(s_pos - center_pos, center_n));
				float w_z = exp(-plane_dist / max(plane_eps * 2.0, 0.02));
				float w_n = pow(max(dot(center_n, s_n), 0.0), 8.0);
				float w = w_z * w_n;
				vec3 s_rad = s_refl.rgb / max(s_refl.a, 1e-4);
				sum_rad += s_rad * w;
				w_sum += w;
			}
		}
	}

	if (w_sum > 1e-5) {
		vec3 out_rad = sum_rad / w_sum;
		imageStore(output_refl, full_px, vec4(out_rad * coverage, coverage));
	} else {
		imageStore(output_refl, full_px, vec4(0.0));
	}
}

#endif // MODE_UPSAMPLE
