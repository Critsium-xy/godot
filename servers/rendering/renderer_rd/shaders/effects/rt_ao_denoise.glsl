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

layout(set = 0, binding = 0) uniform sampler2D current_ao;
layout(set = 0, binding = 1) uniform sampler2D history_ao;
layout(set = 0, binding = 2) uniform sampler2D prev_moments_buffer;
layout(set = 0, binding = 3) uniform sampler2D depth_buffer;
layout(set = 0, binding = 4) uniform sampler2D normal_roughness_buffer;
layout(set = 0, binding = 5) uniform sampler2D prev_guides_buffer;
layout(rgba16f, set = 0, binding = 6) uniform restrict writeonly image2D output_history;
layout(rgba16f, set = 0, binding = 7) uniform restrict writeonly image2D output_moments;
layout(rgba16f, set = 0, binding = 8) uniform restrict writeonly image2D output_atrous_seed;
layout(r16f, set = 0, binding = 9) uniform restrict writeonly image2D output_atrous_var;

layout(set = 0, binding = 10, std140) uniform TemporalParams {
	mat4 inv_projection;
	mat4 reprojection;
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
	if (depth <= 0.0) {
		imageStore(output_history, pixel_pos, vec4(0.0, 1.0, 0.0, 1.0));
		imageStore(output_moments, pixel_pos, vec4(1.0, 1.0, 0.0, 0.0));
		imageStore(output_atrous_seed, pixel_pos, vec4(0.0, 1.0, 0.0, 1.0));
		imageStore(output_atrous_var, pixel_pos, vec4(0.0));
		return;
	}

	vec4 cur_sample = texelFetch(current_ao, pixel_pos, 0);
	vec3 cur_bent = cur_sample.xyz;
	float cur_vis = clamp(cur_sample.w, 0.0, 1.0);

	vec2 inv_full = 1.0 / vec2(params.full_size);
	vec2 uv = (vec2(full_pixel) + 0.5) * inv_full;
	vec3 cur_view_pos = reconstruct_view_pos(uv, depth);
	vec3 cur_view_normal = decode_view_normal(texelFetch(normal_roughness_buffer, full_pixel, 0).xyz);
	vec3 cur_world_normal = safe_normalize(mat3(params.cam_transform) * cur_view_normal, vec3(0.0, 1.0, 0.0));

	// 5x5 geometry-aware neighborhood moment estimation for responsive disocclusion & variance clamping.
	float m1 = cur_vis;
	float m2 = cur_vis * cur_vis;
	vec3 bn_m1 = cur_bent;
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
			vec3 s_view_normal = decode_view_normal(texelFetch(normal_roughness_buffer, fp, 0).xyz);
			float n_dot = dot(cur_view_normal, s_view_normal);
			if (n_dot < 0.55) {
				continue;
			}
			vec3 s_view_pos = reconstruct_view_pos((vec2(fp) + 0.5) * inv_full, s_depth);
			float plane_dist = abs(dot(s_view_pos - cur_view_pos, cur_view_normal));
			if (plane_dist > plane_scale) {
				continue;
			}
			vec4 s_val = texelFetch(current_ao, p, 0);
			float s_vis = clamp(s_val.w, 0.0, 1.0);
			float w = exp(-plane_dist / max(plane_scale * 0.5, 0.005)) * (n_dot * n_dot);
			m1 += s_vis * w;
			m2 += (s_vis * s_vis) * w;
			bn_m1 += s_val.xyz * w;
			w_sum += w;
		}
	}

	float spatial_mean = m1 / w_sum;
	vec3 spatial_bent_mean = bn_m1 / w_sum;
	float spatial_var = max(m2 / w_sum - spatial_mean * spatial_mean, 0.0);
	float spatial_sigma = sqrt(spatial_var);

	bool valid_hist = false;
	vec4 hist = vec4(0.0);
	vec3 prev_m = vec3(0.0);
	float hw_sum = 0.0;

	if (params.history_valid != 0u) {
		vec4 cur_clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
		vec4 prev_clip = params.reprojection * cur_clip;
		if (prev_clip.w > 1e-5) {
			vec3 prev_ndc = prev_clip.xyz / prev_clip.w;
			vec2 surf_uv = prev_ndc.xy * 0.5 + 0.5;
			if (all(greaterThanEqual(surf_uv, vec2(0.0))) && all(lessThanEqual(surf_uv, vec2(1.0))) && prev_ndc.z > 0.0 && prev_ndc.z <= 1.0) {
				// Exact inverse of full_pixel = tp * 2 so odd internal resolutions (e.g. DLSS 0.67x) have zero drift.
				float expected_prev_lin_z = linearize_prev_depth(prev_ndc.z);

				vec2 fc = (params.half_res != 0u) ? ((surf_uv * vec2(params.full_size) - 0.5) * 0.5) : (surf_uv * vec2(params.full_size) - 0.5);
				ivec2 base_p = ivec2(floor(fc));
				vec2 f = clamp(fc - vec2(base_p), vec2(0.0), vec2(1.0));

				for (int dy = 0; dy <= 1; dy++) {
					for (int dx = 0; dx <= 1; dx++) {
						ivec2 tp = clamp(base_p + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
						vec4 prev_nd = texelFetch(prev_guides_buffer, tp, 0);
						float prev_lin_z = prev_nd.w;
						if (prev_lin_z <= 0.0) {
							continue;
						}
						float depth_diff = abs(expected_prev_lin_z - prev_lin_z) / max(expected_prev_lin_z, 0.05);
						if (depth_diff <= 0.06 && dot(cur_world_normal, prev_nd.xyz) >= 0.75) {
							float bw = ((dx == 0) ? (1.0 - f.x) : f.x) * ((dy == 0) ? (1.0 - f.y) : f.y);
							hist += texelFetch(history_ao, tp, 0) * bw;
							prev_m += texelFetch(prev_moments_buffer, tp, 0).rgb * bw;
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
		imageStore(output_history, pixel_pos, vec4(spatial_bent_mean, spatial_mean));
		imageStore(output_moments, pixel_pos, vec4(spatial_mean, spatial_mean * spatial_mean + spatial_var, 1.0, 0.0));
		imageStore(output_atrous_seed, pixel_pos, vec4(spatial_bent_mean, spatial_mean));
		imageStore(output_atrous_var, pixel_pos, vec4(max(spatial_var, 0.04), 0.0, 0.0, 0.0));
		return;
	}

	float hist_len = max(prev_m.b, 1.0);
	float clamp_gamma = mix(2.0, 3.0, clamp((hist_len - 1.0) / 8.0, 0.0, 1.0));
	float clamp_pad = spatial_sigma * clamp_gamma + 0.04;
	float clamped_hist_vis = clamp(hist.w, max(spatial_mean - clamp_pad, 0.0), min(spatial_mean + clamp_pad, 1.0));

	if (abs(hist.w - clamped_hist_vis) > 0.16) {
		hist_len = min(hist_len, 4.0);
	}
	// On partial silhouette disocclusion edges, gently trim history weight for instant crisp motion edges.
	hist_len *= mix(0.5, 1.0, clamp(hw_sum, 0.0, 1.0));

	float accum_count = min(hist_len + 1.0, params.max_history_weight);
	float alpha_ao = 1.0 / accum_count;
	float alpha_moments = max(alpha_ao, 0.15);

	float result_vis = mix(clamped_hist_vis, cur_vis, alpha_ao);
	vec3 result_bent = mix(hist.xyz, cur_bent, alpha_ao);
	vec2 moments = mix(prev_m.rg, vec2(cur_vis, cur_vis * cur_vis), alpha_moments);

	float temporal_var = max(moments.y - moments.x * moments.x, 0.0);
	float spatial_weight = clamp((8.0 - accum_count) / 7.0, 0.2, 1.0);
	float out_variance = max(temporal_var, spatial_var * spatial_weight);

	if (any(isnan(result_bent)) || any(isinf(result_bent)) || isnan(result_vis) || isinf(result_vis)) {
		result_bent = cur_world_normal;
		result_vis = cur_vis;
	}
	if (any(isnan(moments)) || any(isinf(moments)) || isnan(out_variance) || isinf(out_variance)) {
		moments = vec2(cur_vis, cur_vis * cur_vis);
		out_variance = 0.04;
	}

	imageStore(output_history, pixel_pos, vec4(result_bent, result_vis));
	imageStore(output_moments, pixel_pos, vec4(moments.x, moments.y, accum_count, 0.0));
	imageStore(output_atrous_seed, pixel_pos, vec4(result_bent, result_vis));
	imageStore(output_atrous_var, pixel_pos, vec4(out_variance, 0.0, 0.0, 0.0));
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

layout(set = 0, binding = 0) uniform sampler2D input_ao;
layout(set = 0, binding = 1) uniform sampler2D input_var;
layout(set = 0, binding = 2) uniform sampler2D depth_buffer;
layout(set = 0, binding = 3) uniform sampler2D normal_roughness_buffer;
layout(rgba16f, set = 0, binding = 4) uniform restrict writeonly image2D output_ao;
layout(r16f, set = 0, binding = 5) uniform restrict writeonly image2D output_var;

layout(set = 0, binding = 6, std140) uniform AtrousParams {
	mat4 inv_projection;
	ivec2 trace_size;
	ivec2 full_size;
	int step_size;
	float phi_ao;
	uint half_res;
	uint pad0;
}
params;

layout(push_constant, std430) uniform AtrousPassPC {
	int step_size;
	float phi_ao;
	uint pass_flags;
	uint pad0;
}
pass_pc;

ivec2 to_full_pixel(ivec2 p) {
	ivec2 fp = (params.half_res != 0u) ? (p * 2) : p;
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

	ivec2 full_pixel = to_full_pixel(pixel_pos);
	float center_depth = texelFetch(depth_buffer, full_pixel, 0).x;
	if (center_depth <= 0.0) {
		imageStore(output_ao, pixel_pos, vec4(0.0, 1.0, 0.0, 1.0));
		imageStore(output_var, pixel_pos, vec4(0.0));
		return;
	}

	vec4 center = texelFetch(input_ao, pixel_pos, 0);
	float center_var = texelFetch(input_var, pixel_pos, 0).r;

	// 3x3 Gaussian pre-filter on variance (SVGF variance stabilization).
	const float g_weights[3] = float[3](0.25, 0.125, 0.0625);
	float filtered_var = 0.0;
	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			ivec2 p = clamp(pixel_pos + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
			float v = texelFetch(input_var, p, 0).r;
			filtered_var += v * g_weights[abs(dx) + abs(dy)];
		}
	}

	float effective_var = (pass_pc.step_size == 1) ? max(filtered_var, 0.0015) : filtered_var;
	if (effective_var < 1e-5) {
		imageStore(output_ao, pixel_pos, center);
		imageStore(output_var, pixel_pos, vec4(0.0));
		return;
	}

	vec2 inv_full = 1.0 / vec2(params.full_size);
	vec3 center_pos = reconstruct_view_pos((vec2(full_pixel) + 0.5) * inv_full, center_depth);
	vec3 center_n = decode_view_normal(texelFetch(normal_roughness_buffer, full_pixel, 0).xyz);

	float plane_eps = max(abs(center_pos.z) * 0.025, 0.012);
	float phi_v = pass_pc.phi_ao * sqrt(max(effective_var, 0.0)) + 0.03;

	const float kernel[3] = float[3](1.0, 2.0 / 3.0, 1.0 / 6.0);

	vec4 sum_val = center;
	float sum_var = center_var;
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

			ivec2 fp = to_full_pixel(p);
			float sample_depth = texelFetch(depth_buffer, fp, 0).x;
			if (sample_depth <= 0.0) {
				continue;
			}

			vec3 sample_pos = reconstruct_view_pos((vec2(fp) + 0.5) * inv_full, sample_depth);
			vec3 sample_n = decode_view_normal(texelFetch(normal_roughness_buffer, fp, 0).xyz);
			vec4 sample_ao = texelFetch(input_ao, p, 0);
			float sample_var = texelFetch(input_var, p, 0).r;

			float plane_dist = abs(dot(sample_pos - center_pos, center_n));
			float w_z = exp(-plane_dist / plane_eps);
			float w_n = pow(max(dot(center_n, sample_n), 0.0), 16.0);
			float w_v = exp(-abs(center.w - sample_ao.w) / phi_v);

			float w = kernel[abs(dx)] * kernel[abs(dy)] * w_z * w_n * w_v;
			sum_val += sample_ao * w;
			sum_var += sample_var * (w * w);
			weight_sum += w;
		}
	}

	float inv_w = 1.0 / max(weight_sum, 1e-5);
	vec4 filtered = sum_val * inv_w;
	filtered.w = clamp(filtered.w, 0.0, 1.0);
	float out_var = sum_var * (inv_w * inv_w);
	imageStore(output_ao, pixel_pos, filtered);
	imageStore(output_var, pixel_pos, vec4(out_var, 0.0, 0.0, 0.0));
}

#endif // MODE_ATROUS

#ifdef MODE_RESOLVE

layout(set = 0, binding = 0) uniform sampler2D input_ao;
layout(set = 0, binding = 1) uniform sampler2D depth_buffer;
layout(set = 0, binding = 2) uniform sampler2D normal_roughness_buffer;
// R = final AO [0, 1], GBA = view-space bent normal * 0.5 + 0.5
layout(rgba8, set = 0, binding = 3) uniform restrict writeonly image2D output_ao_final;

layout(set = 0, binding = 4, std140) uniform ResolveParams {
	mat4 inv_projection;
	mat4 cam_transform;
	ivec2 trace_size;
	ivec2 full_size;
	float intensity;
	float power;
	uint half_res;
	uint pad0;
}
params;

vec3 reconstruct_view_pos(vec2 uv, float depth) {
	vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 v = params.inv_projection * clip;
	return v.xyz / v.w;
}

void main() {
	ivec2 full_pixel = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(full_pixel, params.full_size))) {
		return;
	}

	float center_depth = texelFetch(depth_buffer, full_pixel, 0).x;
	if (center_depth <= 0.0) {
		imageStore(output_ao_final, full_pixel, vec4(1.0, 0.5, 0.5, 1.0));
		return;
	}

	vec3 center_n = decode_view_normal(texelFetch(normal_roughness_buffer, full_pixel, 0).xyz);
	vec3 center_world_n = safe_normalize(mat3(params.cam_transform) * center_n, vec3(0.0, 1.0, 0.0));

	vec4 val = vec4(center_world_n, 1.0);

	if (params.half_res == 0u) {
		val = texelFetch(input_ao, clamp(full_pixel, ivec2(0), params.trace_size - ivec2(1)), 0);
	} else {
		// Joint bilateral 2x2 upsample preserving full-resolution silhouette & crease edges.
		vec2 inv_full = 1.0 / vec2(params.full_size);
		vec3 center_pos = reconstruct_view_pos((vec2(full_pixel) + 0.5) * inv_full, center_depth);
		float plane_eps = max(abs(center_pos.z) * 0.025, 0.01);

		vec2 half_coord = vec2(full_pixel) * 0.5;
		ivec2 base = ivec2(floor(half_coord));
		vec2 f = clamp(half_coord - vec2(base), vec2(0.0), vec2(1.0));

		vec4 val_sum = vec4(0.0);
		float w_sum = 0.0;
		vec4 best_val = vec4(center_world_n, 1.0);
		float best_score = -1.0;

		for (int dy = 0; dy <= 1; dy++) {
			for (int dx = 0; dx <= 1; dx++) {
				ivec2 hp = clamp(base + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
				ivec2 sfp = clamp(hp * 2, ivec2(0), params.full_size - ivec2(1));
				float s_depth = texelFetch(depth_buffer, sfp, 0).x;
				if (s_depth <= 0.0) {
					continue;
				}
				vec3 s_pos = reconstruct_view_pos((vec2(sfp) + 0.5) * inv_full, s_depth);
				vec3 s_n = decode_view_normal(texelFetch(normal_roughness_buffer, sfp, 0).xyz);
				vec4 s_val = texelFetch(input_ao, hp, 0);

				float plane_dist = abs(dot(s_pos - center_pos, center_n));
				float w_z = exp(-plane_dist / plane_eps);
				float w_n = pow(max(dot(center_n, s_n), 0.0), 16.0);
				float w_bilin = ((dx == 0) ? (1.0 - f.x) : f.x) * ((dy == 0) ? (1.0 - f.y) : f.y);
				float geo_score = w_z * w_n;
				if (geo_score > best_score) {
					best_score = geo_score;
					best_val = s_val;
				}
				float w = w_bilin * geo_score;
				val_sum += s_val * w;
				w_sum += w;
			}
		}

		if (w_sum > 1e-4) {
			val = val_sum / w_sum;
		} else if (best_score >= 0.0) {
			val = best_val;
		} else {
			val = texelFetch(input_ao, clamp(base, ivec2(0), params.trace_size - ivec2(1)), 0);
		}
	}

	float vis = clamp(val.w, 0.0, 1.0);

	// Scale intensity by 0.5 so Godot's default ssao_intensity=2.0 maps to 1.0x physically-based cosine-weighted AO,
	// preserving smooth tonal gradation in 90-degree creases and deep crevices without crushing to flat black.
	float obscurance = clamp((1.0 - vis) * max(params.intensity, 0.0) * 0.5, 0.0, 0.98);
	float final_ao = pow(clamp(1.0 - obscurance, 0.0, 1.0), max(params.power, 0.01));

	// Convert denoised world-space bent normal back into current-frame view space.
	vec3 bent_world = val.xyz;
	float bn_len = length(bent_world);
	vec3 bn_world_dir = (bn_len > 1e-3) ? (bent_world / bn_len) : center_world_n;
	// Smoothly fall back to geometric normal only in near-total occlusion to avoid noisy flips.
	bn_world_dir = safe_normalize(mix(center_world_n, bn_world_dir, clamp(bn_len * 4.0, 0.0, 1.0)), center_world_n);
	vec3 bn_view = safe_normalize(transpose(mat3(params.cam_transform)) * bn_world_dir, center_n);

	imageStore(output_ao_final, full_pixel, vec4(final_ao, bn_view * 0.5 + 0.5));
}

#endif // MODE_RESOLVE
