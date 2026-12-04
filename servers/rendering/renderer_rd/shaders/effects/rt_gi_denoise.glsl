#[compute]

#version 450

#VERSION_DEFINES

#include "rt_common_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

vec3 safe_normalize(vec3 v, vec3 fallback) {
	float len_sq = dot(v, v);
	return (len_sq > 1e-12) ? (v * inversesqrt(len_sq)) : fallback;
}

vec3 decode_view_normal(vec3 raw) {
	return safe_normalize(raw * 2.0 - 1.0, vec3(0.0, 0.0, 1.0));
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

layout(set = 0, binding = 0) uniform sampler2D current_irrad;
layout(set = 0, binding = 1) uniform sampler2D current_sh_dir;
layout(set = 0, binding = 2) uniform sampler2D history_irrad;
layout(set = 0, binding = 3) uniform sampler2D history_sh_dir;
layout(set = 0, binding = 4) uniform sampler2D prev_moments_buffer;
layout(set = 0, binding = 5) uniform sampler2D depth_buffer;
layout(set = 0, binding = 6) uniform sampler2D normal_roughness_buffer;
layout(set = 0, binding = 7) uniform sampler2D prev_guides_buffer;
layout(rgba16f, set = 0, binding = 8) uniform restrict writeonly image2D output_history_irrad;
layout(rgba16f, set = 0, binding = 9) uniform restrict writeonly image2D output_history_sh_dir;
layout(rg16f, set = 0, binding = 10) uniform restrict writeonly image2D output_moments;
layout(rgba16f, set = 0, binding = 11) uniform restrict writeonly image2D output_atrous_irrad;
layout(rgba16f, set = 0, binding = 12) uniform restrict writeonly image2D output_atrous_sh_dir;
layout(set = 0, binding = 14) uniform sampler2D velocity_buffer;
layout(set = 0, binding = 15, std430) restrict readonly buffer SharcKeysBuffer {
	uint keys[];
}
sharc_keys;
layout(set = 0, binding = 16, std430) restrict readonly buffer SharcResolvedBuffer {
	vec4 resolved[];
}
sharc_resolved;

layout(set = 0, binding = 13, std140) uniform TemporalParams {
	mat4 inv_projection;
	mat4 reprojection;
	mat4 prev_inv_projection;
	mat4 cam_transform;
	ivec2 trace_size;
	ivec2 full_size;
	uint history_valid;
	float max_history_weight;
	uint half_res;
	uint flags; // bit 0: has_velocity, bit 1: has_sharc
	float sharc_cell_size;
	float pad1;
	float pad2;
	float pad3;
}
params;

bool denoise_sharc_query_level(vec3 world_pos, uint nface, uint level, float cell_size, out vec3 out_irrad) {
	uint base_slot, checksum;
	sharc_compute_level_hash(world_pos, nface, level, cell_size, base_slot, checksum);
	for (uint p = 0u; p < SHARC_MAX_PROBES; ++p) {
		uint slot = (base_slot + p) & SHARC_MASK;
		if (sharc_keys.keys[slot] == checksum) {
			vec4 val = sharc_resolved.resolved[slot];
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

bool denoise_sharc_query(vec3 world_pos, vec3 world_normal, out vec3 out_irrad) {
	if (!bool(params.flags & 2u)) {
		out_irrad = vec3(0.0);
		return false;
	}
	uint level = sharc_compute_level(world_pos, params.cam_transform[3].xyz, params.sharc_cell_size);
	uint nface = sharc_quantize_normal(world_normal);
	if (denoise_sharc_query_level(world_pos, nface, level, params.sharc_cell_size, out_irrad)) {
		return true;
	}
	if (level < SHARC_MAX_LEVEL && denoise_sharc_query_level(world_pos, nface, level + 1u, params.sharc_cell_size, out_irrad)) {
		return true;
	}
	if (level + 2u <= SHARC_MAX_LEVEL && denoise_sharc_query_level(world_pos, nface, level + 2u, params.sharc_cell_size, out_irrad)) {
		return true;
	}
	out_irrad = vec3(0.0);
	return false;
}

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
		imageStore(output_history_irrad, pixel_pos, vec4(0.0));
		imageStore(output_history_sh_dir, pixel_pos, vec4(0.0));
		imageStore(output_moments, pixel_pos, vec4(0.0));
		imageStore(output_atrous_irrad, pixel_pos, vec4(0.0));
		imageStore(output_atrous_sh_dir, pixel_pos, vec4(0.0));
		return;
	}

	vec3 cur_rgb = max(texelFetch(current_irrad, pixel_pos, 0).rgb, vec3(0.0));
	vec4 cur_sh = texelFetch(current_sh_dir, pixel_pos, 0);
	vec3 cur_comp = rt_compress(cur_rgb);

	vec2 inv_full = 1.0 / vec2(params.full_size);
	vec2 uv = (vec2(full_pixel) + 0.5) * inv_full;
	vec3 cur_view_pos = reconstruct_view_pos(uv, depth);
	vec3 cur_view_normal = decode_view_normal(texelFetch(normal_roughness_buffer, full_pixel, 0).xyz);
	vec3 cur_world_normal = safe_normalize(mat3(params.cam_transform) * cur_view_normal, vec3(0.0, 1.0, 0.0));
	vec3 cur_world_pos = (params.cam_transform * vec4(cur_view_pos, 1.0)).xyz;

	// 5x5 geometry-aware bilateral neighborhood statistics in Reinhard-compressed space.
	vec3 m1 = cur_comp;
	vec3 m2 = cur_comp * cur_comp;
	vec4 sh_m1 = cur_sh;
	float w_sum = 1.0;
	float plane_scale = max(abs(cur_view_pos.z) * 0.045, 0.025);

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
			if (n_dot < 0.45) {
				continue;
			}
			vec3 s_view_pos = reconstruct_view_pos((vec2(fp) + 0.5) * inv_full, s_depth);
			float plane_dist = abs(dot(s_view_pos - cur_view_pos, cur_view_normal));
			if (plane_dist > plane_scale) {
				continue;
			}
			vec3 s_rgb = max(texelFetch(current_irrad, p, 0).rgb, vec3(0.0));
			vec4 s_sh = texelFetch(current_sh_dir, p, 0);
			vec3 c = rt_compress(s_rgb);
			float w = exp(-plane_dist / max(plane_scale * 0.5, 0.005)) * (n_dot * n_dot);
			m1 += c * w;
			m2 += (c * c) * w;
			sh_m1 += s_sh * w;
			w_sum += w;
		}
	}

	vec3 spatial_mean_comp = m1 / w_sum;
	vec4 spatial_sh_mean = sh_m1 / w_sum;
	vec3 spatial_var_rgb = max(m2 / w_sum - spatial_mean_comp * spatial_mean_comp, vec3(0.0));
	vec3 spatial_sigma = sqrt(spatial_var_rgb);
	float spatial_var = max(spatial_var_rgb.r, max(spatial_var_rgb.g, spatial_var_rgb.b));

	bool valid_hist = false;
	vec4 hist_irrad = vec4(0.0);
	vec4 hist_sh = vec4(0.0);
	vec2 prev_m = vec2(0.0);

	if (params.history_valid != 0u) {
		vec4 cur_clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
		vec4 prev_clip = params.reprojection * cur_clip;
		bool static_valid = (prev_clip.w > 1e-5);
		vec3 prev_ndc = static_valid ? (prev_clip.xyz / prev_clip.w) : vec3(-2.0);
		bool static_in_z = static_valid && prev_ndc.z > 0.0 && prev_ndc.z <= 1.0;
		vec2 static_surf_uv = prev_ndc.xy * 0.5 + 0.5;
		vec2 surf_uv = static_surf_uv;
		bool is_moving = false;
		bool has_vel_uv = false;
		if (bool(params.flags & 1u)) {
			vec2 vel = texelFetch(velocity_buffer, full_pixel, 0).xy;
			if (!any(isnan(vel)) && !any(isinf(vel))) {
				surf_uv = uv + vel;
				has_vel_uv = true;
				is_moving = !static_in_z || length(surf_uv - static_surf_uv) > 0.0005;
			}
		}
		if (all(greaterThanEqual(surf_uv, vec2(0.0))) && all(lessThanEqual(surf_uv, vec2(1.0))) && (is_moving ? has_vel_uv : static_in_z)) {
			float cur_lin_z = abs(cur_view_pos.z);
			float expected_prev_lin_z = static_in_z ? linearize_prev_depth(prev_ndc.z) : cur_lin_z;
			float max_depth_diff = is_moving ? 0.16 : 0.06;
			float min_n_dot = is_moving ? 0.45 : 0.72;

			// Explicit 2x2 bilateral bilinear fetch: never mixes foreground & background texels across silhouettes!
			vec2 fc = (params.half_res != 0u) ? ((surf_uv * vec2(params.full_size) - 0.5) * 0.5) : (surf_uv * vec2(params.full_size) - 0.5);
			ivec2 base_p = ivec2(floor(fc));
			vec2 f = clamp(fc - vec2(base_p), vec2(0.0), vec2(1.0));

			float hw_sum = 0.0;
			for (int dy = 0; dy <= 1; dy++) {
				for (int dx = 0; dx <= 1; dx++) {
					ivec2 tp = clamp(base_p + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
					vec4 prev_nd = texelFetch(prev_guides_buffer, tp, 0);
					float prev_lin_z = prev_nd.w;
					if (prev_lin_z <= 0.0) {
						continue;
					}
					float depth_diff = abs(expected_prev_lin_z - prev_lin_z) / max(expected_prev_lin_z, 0.05);
					if (is_moving) {
						float depth_diff_view = abs(cur_lin_z - prev_lin_z) / max(cur_lin_z, 0.05);
						depth_diff = min(depth_diff, depth_diff_view);
					}
					if (depth_diff <= max_depth_diff && dot(cur_world_normal, prev_nd.xyz) >= min_n_dot) {
						float bw = ((dx == 0) ? (1.0 - f.x) : f.x) * ((dy == 0) ? (1.0 - f.y) : f.y);
						hist_irrad += texelFetch(history_irrad, tp, 0) * bw;
						hist_sh += texelFetch(history_sh_dir, tp, 0) * bw;
						prev_m += texelFetch(prev_moments_buffer, tp, 0).rg * bw;
						hw_sum += bw;
					}
				}
			}
			if (hw_sum > 1e-4) {
				float inv_hw = 1.0 / hw_sum;
				hist_irrad *= inv_hw;
				hist_sh *= inv_hw;
				prev_m *= inv_hw;
				valid_hist = true;
			}
		}
	}

	if (!valid_hist) {
		vec3 seed_rgb = rt_decompress(spatial_mean_comp);
		float seed_cnt = 1.0;
		float seed_var = max(spatial_var, 0.08);
		vec3 sharc_irrad;
		if (denoise_sharc_query(cur_world_pos, cur_world_normal, sharc_irrad)) {
			// Seed disoccluded pixels from converged world-space SHaRC cache so newly uncovered
			// indoor regions never flash black before ReSTIR temporal reservoirs lock on.
			seed_rgb = mix(seed_rgb, sharc_irrad, 0.75);
			seed_cnt = 2.0;
			seed_var = max(spatial_var * 0.5, 0.04);
		}
		float seed_lum = rt_luma(rt_compress(seed_rgb));
		imageStore(output_history_irrad, pixel_pos, vec4(seed_rgb, seed_cnt));
		imageStore(output_history_sh_dir, pixel_pos, spatial_sh_mean);
		imageStore(output_moments, pixel_pos, vec4(seed_lum, seed_lum * seed_lum + seed_var, 0.0, 0.0));
		imageStore(output_atrous_irrad, pixel_pos, vec4(seed_rgb, seed_var));
		imageStore(output_atrous_sh_dir, pixel_pos, spatial_sh_mean);
		return;
	}

	float hist_len = max(hist_irrad.a, 1.0);
	vec3 hist_comp = rt_compress(hist_irrad.rgb);

	// Firefly suppression on incoming ReSTIR sample + wide anti-lag history guard.
	vec3 cur_upper = max(spatial_mean_comp + spatial_sigma * 2.8 + vec3(0.15), hist_comp + vec3(0.28));
	vec3 safe_cur_comp = min(cur_comp, min(cur_upper, vec3(0.999)));

	// During the first few frames after disocclusion, guard against 1-spp dark misses flashing black.
	if (hist_len < 4.0) {
		vec3 sharc_irrad;
		if (denoise_sharc_query(cur_world_pos, cur_world_normal, sharc_irrad)) {
			vec3 sharc_comp = rt_compress(sharc_irrad);
			if (rt_luma(safe_cur_comp) < rt_luma(sharc_comp) * 0.25) {
				safe_cur_comp = mix(safe_cur_comp, sharc_comp, 0.35);
			}
		}
	}

	vec3 wide_pad = spatial_sigma * 3.5 + vec3(0.18);
	vec3 clamped_hist_comp = clamp(hist_comp, max(spatial_mean_comp - wide_pad, vec3(0.0)), min(spatial_mean_comp + wide_pad, vec3(0.999)));
	vec3 guided_hist_comp = mix(hist_comp, clamped_hist_comp, 0.25);

	float accum_count = min(hist_len + 1.0, params.max_history_weight);
	float alpha_color = 1.0 / accum_count;
	float alpha_moments = max(alpha_color, 0.10);

	vec3 cur_input_comp = (hist_len < 3.0) ? mix(spatial_mean_comp, safe_cur_comp, 0.5) : safe_cur_comp;
	vec4 cur_input_sh = (hist_len < 3.0) ? mix(spatial_sh_mean, cur_sh, 0.5) : cur_sh;

	vec3 blended_comp = mix(guided_hist_comp, cur_input_comp, alpha_color);
	vec3 result_rgb = rt_decompress(blended_comp);
	vec4 result_sh = mix(hist_sh, cur_input_sh, alpha_color);
	float safe_cur_lum = rt_luma(safe_cur_comp);
	vec2 moments = mix(prev_m, vec2(safe_cur_lum, safe_cur_lum * safe_cur_lum), alpha_moments);

	float temporal_var = max(moments.y - moments.x * moments.x, 0.0);
	float spatial_weight = clamp((10.0 - accum_count) / 9.0, 0.25, 1.0);
	float out_variance = max(temporal_var, spatial_var * spatial_weight);

	if (any(isnan(result_rgb)) || any(isinf(result_rgb))) {
		result_rgb = vec3(0.0);
	}
	if (any(isnan(result_sh)) || any(isinf(result_sh))) {
		result_sh = vec4(0.0);
	}
	if (any(isnan(moments)) || any(isinf(moments)) || isnan(out_variance) || isinf(out_variance)) {
		moments = vec2(0.0);
		out_variance = 0.08;
	}

	imageStore(output_history_irrad, pixel_pos, vec4(result_rgb, accum_count));
	imageStore(output_history_sh_dir, pixel_pos, result_sh);
	imageStore(output_moments, pixel_pos, vec4(moments.x, moments.y, 0.0, 0.0));
	imageStore(output_atrous_irrad, pixel_pos, vec4(result_rgb, out_variance));
	imageStore(output_atrous_sh_dir, pixel_pos, result_sh);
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

layout(set = 0, binding = 0) uniform sampler2D input_irrad;
layout(set = 0, binding = 1) uniform sampler2D input_sh_dir;
layout(set = 0, binding = 2) uniform sampler2D depth_buffer;
layout(set = 0, binding = 3) uniform sampler2D normal_roughness_buffer;
layout(set = 0, binding = 4) uniform sampler2D raw_hit_dist_buffer;
layout(rgba16f, set = 0, binding = 5) uniform restrict writeonly image2D output_irrad;
layout(rgba16f, set = 0, binding = 6) uniform restrict writeonly image2D output_sh_dir;

layout(set = 0, binding = 7, std140) uniform AtrousParams {
	mat4 inv_projection;
	ivec2 trace_size;
	ivec2 full_size;
	int step_size;
	float phi_color;
	uint half_res;
	uint pad0;
}
params;

layout(push_constant, std430) uniform AtrousPassPC {
	int step_size;
	float phi_color;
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
		imageStore(output_irrad, pixel_pos, vec4(0.0));
		imageStore(output_sh_dir, pixel_pos, vec4(0.0));
		return;
	}

	vec4 center_irrad = texelFetch(input_irrad, pixel_pos, 0);
	vec4 center_sh = texelFetch(input_sh_dir, pixel_pos, 0);

	// 3x3 Gaussian pre-filter on variance (SVGF stabilization).
	const float g_weights[3] = float[3](0.25, 0.125, 0.0625);
	float filtered_var = 0.0;
	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			ivec2 p = clamp(pixel_pos + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
			float v = texelFetch(input_irrad, p, 0).a;
			filtered_var += v * g_weights[abs(dx) + abs(dy)];
		}
	}

	// Keep a tiny variance floor on the finest step=1 polish pass so residual 1-2px ReSTIR stipple is always smoothed.
	float effective_var = (pass_pc.step_size == 1) ? max(filtered_var, 0.0025) : filtered_var;
	if (effective_var < 1e-6) {
		imageStore(output_irrad, pixel_pos, vec4(center_irrad.rgb, 0.0));
		imageStore(output_sh_dir, pixel_pos, center_sh);
		return;
	}

	vec2 inv_full = 1.0 / vec2(params.full_size);
	vec3 center_pos = reconstruct_view_pos((vec2(full_pixel) + 0.5) * inv_full, center_depth);
	vec3 center_n = decode_view_normal(texelFetch(normal_roughness_buffer, full_pixel, 0).xyz);
	vec3 center_comp = rt_compress(center_irrad.rgb);

	// Hit-distance-adaptive spatial scale: tighten kernel in close contact crevices (< 1m),
	// smoothly widen for distant skylight & cross-room indirect bounce.
	float hit_dist = texelFetch(raw_hit_dist_buffer, pixel_pos, 0).a;
	float contact_scale = clamp(hit_dist * 0.75 + 0.35, 0.35, 1.0);
	float plane_eps = max(abs(center_pos.z) * 0.03, 0.02) * contact_scale;
	float phi_c = pass_pc.phi_color * sqrt(max(effective_var, 0.0)) + 0.07;

	const float kernel[3] = float[3](1.0, 2.0 / 3.0, 1.0 / 6.0);

	vec3 sum_rgb = center_irrad.rgb;
	vec4 sum_sh = center_sh;
	float sum_var = center_irrad.a;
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
			vec4 sample_irrad = texelFetch(input_irrad, p, 0);
			vec4 sample_sh = texelFetch(input_sh_dir, p, 0);

			float plane_dist = abs(dot(sample_pos - center_pos, center_n));
			float w_z = exp(-plane_dist / plane_eps);
			float w_n = pow(max(dot(center_n, sample_n), 0.0), 10.0);
			float c_diff = length(center_comp - rt_compress(sample_irrad.rgb));
			float w_c = exp(-c_diff / phi_c);

			float w = kernel[abs(dx)] * kernel[abs(dy)] * w_z * w_n * w_c;
			sum_rgb += sample_irrad.rgb * w;
			sum_sh += sample_sh * w;
			sum_var += sample_irrad.a * (w * w);
			weight_sum += w;
		}
	}

	float inv_w = 1.0 / max(weight_sum, 1e-5);
	imageStore(output_irrad, pixel_pos, vec4(max(sum_rgb * inv_w, vec3(0.0)), sum_var * (inv_w * inv_w)));
	imageStore(output_sh_dir, pixel_pos, sum_sh * inv_w);
}

#endif // MODE_ATROUS

#ifdef MODE_STABILIZE

// ReBLUR-style Post-À-Trous Temporal Stabilization:
// Operates on the already spatially denoised GI signal, locking down any residual low-frequency
// cloud shimmer while staying responsive to dynamic lighting changes via 3x3 AABB clamping.
layout(set = 0, binding = 0) uniform sampler2D cur_filtered_irrad;
layout(set = 0, binding = 1) uniform sampler2D cur_filtered_sh;
layout(set = 0, binding = 2) uniform sampler2D prev_stab_irrad;
layout(set = 0, binding = 3) uniform sampler2D prev_stab_sh;
layout(set = 0, binding = 4) uniform sampler2D depth_buffer;
layout(set = 0, binding = 5) uniform sampler2D normal_roughness_buffer;
layout(set = 0, binding = 6) uniform sampler2D prev_guides_buffer;
layout(rgba16f, set = 0, binding = 7) uniform restrict writeonly image2D out_stab_irrad;
layout(rgba16f, set = 0, binding = 8) uniform restrict writeonly image2D out_stab_sh;
layout(set = 0, binding = 10) uniform sampler2D velocity_buffer;

layout(set = 0, binding = 9, std140) uniform StabilizeParams {
	mat4 inv_projection;
	mat4 reprojection;
	mat4 prev_inv_projection;
	mat4 cam_transform;
	ivec2 trace_size;
	ivec2 full_size;
	uint history_valid;
	uint half_res;
	float blend_factor;
	uint has_velocity;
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
		imageStore(out_stab_irrad, pixel_pos, vec4(0.0));
		imageStore(out_stab_sh, pixel_pos, vec4(0.0));
		return;
	}

	vec3 cur_rgb = max(texelFetch(cur_filtered_irrad, pixel_pos, 0).rgb, vec3(0.0));
	vec4 cur_sh = texelFetch(cur_filtered_sh, pixel_pos, 0);

	if (params.history_valid == 0u) {
		imageStore(out_stab_irrad, pixel_pos, vec4(cur_rgb, 1.0));
		imageStore(out_stab_sh, pixel_pos, cur_sh);
		return;
	}

	vec2 inv_full = 1.0 / vec2(params.full_size);
	vec2 uv = (vec2(full_pixel) + 0.5) * inv_full;
	vec3 cur_view_pos = reconstruct_view_pos(uv, depth);
	vec3 cur_view_n = decode_view_normal(texelFetch(normal_roughness_buffer, full_pixel, 0).xyz);
	vec3 cur_world_n = safe_normalize(mat3(params.cam_transform) * cur_view_n, vec3(0.0, 1.0, 0.0));

	vec4 cur_clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 prev_clip = params.reprojection * cur_clip;
	bool static_valid = (prev_clip.w > 1e-5);
	vec3 prev_ndc = static_valid ? (prev_clip.xyz / prev_clip.w) : vec3(-2.0);
	bool static_in_z = static_valid && prev_ndc.z > 0.0 && prev_ndc.z <= 1.0;
	vec2 static_surf_uv = prev_ndc.xy * 0.5 + 0.5;
	vec2 surf_uv = static_surf_uv;
	bool is_moving = false;
	bool has_vel_uv = false;
	if (params.has_velocity != 0u) {
		vec2 vel = texelFetch(velocity_buffer, full_pixel, 0).xy;
		if (!any(isnan(vel)) && !any(isinf(vel))) {
			surf_uv = uv + vel;
			has_vel_uv = true;
			is_moving = !static_in_z || length(surf_uv - static_surf_uv) > 0.0005;
		}
	}
	if (any(lessThan(surf_uv, vec2(0.0))) || any(greaterThan(surf_uv, vec2(1.0))) || !(is_moving ? has_vel_uv : static_in_z)) {
		imageStore(out_stab_irrad, pixel_pos, vec4(cur_rgb, 1.0));
		imageStore(out_stab_sh, pixel_pos, cur_sh);
		return;
	}

	float cur_lin_z = abs(cur_view_pos.z);
	float expected_z = static_in_z ? linearize_prev_depth(prev_ndc.z) : cur_lin_z;
	float max_z_diff = is_moving ? 0.16 : 0.06;
	float min_n_dot = is_moving ? 0.45 : 0.72;

	// Explicit 2x2 bilateral bilinear history fetch eliminates moving-camera silhouette halos!
	vec2 fc = (params.half_res != 0u) ? ((surf_uv * vec2(params.full_size) - 0.5) * 0.5) : (surf_uv * vec2(params.full_size) - 0.5);
	ivec2 base_p = ivec2(floor(fc));
	vec2 f = clamp(fc - vec2(base_p), vec2(0.0), vec2(1.0));

	vec3 prev_rgb = vec3(0.0);
	vec4 prev_sh = vec4(0.0);
	float hw_sum = 0.0;
	for (int dy = 0; dy <= 1; dy++) {
		for (int dx = 0; dx <= 1; dx++) {
			ivec2 tp = clamp(base_p + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
			vec4 prev_nd = texelFetch(prev_guides_buffer, tp, 0);
			if (prev_nd.w <= 0.0) {
				continue;
			}
			float z_diff = abs(expected_z - prev_nd.w) / max(expected_z, 0.05);
			if (is_moving) {
				float z_diff_view = abs(cur_lin_z - prev_nd.w) / max(cur_lin_z, 0.05);
				z_diff = min(z_diff, z_diff_view);
			}
			if (z_diff <= max_z_diff && dot(cur_world_n, prev_nd.xyz) >= min_n_dot) {
				float bw = ((dx == 0) ? (1.0 - f.x) : f.x) * ((dy == 0) ? (1.0 - f.y) : f.y);
				prev_rgb += max(texelFetch(prev_stab_irrad, tp, 0).rgb, vec3(0.0)) * bw;
				prev_sh += texelFetch(prev_stab_sh, tp, 0) * bw;
				hw_sum += bw;
			}
		}
	}
	if (hw_sum <= 1e-4) {
		imageStore(out_stab_irrad, pixel_pos, vec4(cur_rgb, 1.0));
		imageStore(out_stab_sh, pixel_pos, cur_sh);
		return;
	}
	float inv_hw = 1.0 / hw_sum;
	prev_rgb *= inv_hw;
	prev_sh *= inv_hw;

	// Geometry-aware 3x3 post-filter neighborhood box (strictly ignores across-silhouette neighbors!).
	vec3 cur_comp = rt_compress(cur_rgb);
	vec3 n_min = cur_comp;
	vec3 n_max = cur_comp;
	float plane_eps = max(abs(cur_view_pos.z) * 0.035, 0.02);
	for (int dy = -1; dy <= 1; dy++) {
		for (int dx = -1; dx <= 1; dx++) {
			if (dx == 0 && dy == 0) {
				continue;
			}
			ivec2 p = clamp(pixel_pos + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
			ivec2 fp = to_full_pixel(p);
			float sd = texelFetch(depth_buffer, fp, 0).x;
			if (sd <= 0.0) {
				continue;
			}
			vec3 sn = decode_view_normal(texelFetch(normal_roughness_buffer, fp, 0).xyz);
			if (dot(cur_view_n, sn) < 0.70) {
				continue;
			}
			vec3 sp = reconstruct_view_pos((vec2(fp) + 0.5) * inv_full, sd);
			if (abs(dot(sp - cur_view_pos, cur_view_n)) > plane_eps) {
				continue;
			}
			vec3 c = rt_compress(max(texelFetch(cur_filtered_irrad, p, 0).rgb, vec3(0.0)));
			n_min = min(n_min, c);
			n_max = max(n_max, c);
		}
	}

	vec3 prev_comp = rt_compress(prev_rgb);
	vec3 pad = max((n_max - n_min) * 0.5, vec3(0.025));
	vec3 clamped_prev = clamp(prev_comp, max(n_min - pad, vec3(0.0)), min(n_max + pad, vec3(0.999)));
	// Slightly accelerate blend on partial disocclusion edges (hw_sum < 0.99) for instant clean edges during motion.
	float eff_blend = mix(0.45, params.blend_factor, clamp(hw_sum, 0.0, 1.0));
	vec3 blended_comp = mix(clamped_prev, cur_comp, eff_blend);
	vec3 out_rgb = rt_decompress(blended_comp);
	vec4 out_sh = mix(prev_sh, cur_sh, eff_blend);

	if (any(isnan(out_rgb)) || any(isinf(out_rgb))) {
		out_rgb = vec3(0.0);
	}
	if (any(isnan(out_sh)) || any(isinf(out_sh))) {
		out_sh = vec4(0.0);
	}

	imageStore(out_stab_irrad, pixel_pos, vec4(out_rgb, 1.0));
	imageStore(out_stab_sh, pixel_pos, out_sh);
}

#endif // MODE_STABILIZE

#ifdef MODE_RESOLVE

layout(set = 0, binding = 0) uniform sampler2D input_irrad;
layout(set = 0, binding = 1) uniform sampler2D input_sh_dir;
layout(set = 0, binding = 2) uniform sampler2D depth_buffer;
layout(set = 0, binding = 3) uniform sampler2D normal_roughness_buffer;
layout(rgba16f, set = 0, binding = 4) uniform restrict writeonly image2D output_gi_final;

layout(set = 0, binding = 5, std140) uniform ResolveParams {
	mat4 inv_projection;
	mat4 cam_transform;
	ivec2 trace_size;
	ivec2 full_size;
	float energy;
	uint half_res;
	uint pad0;
	uint pad1;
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
		imageStore(output_gi_final, full_pixel, vec4(0.0));
		return;
	}

	vec3 center_n = decode_view_normal(texelFetch(normal_roughness_buffer, full_pixel, 0).xyz);
	vec3 center_world_n = safe_normalize(mat3(params.cam_transform) * center_n, vec3(0.0, 1.0, 0.0));

	vec3 irrad_rgb = vec3(0.0);
	vec4 sh_dir = vec4(0.0);

	if (params.half_res == 0u) {
		ivec2 tp = clamp(full_pixel, ivec2(0), params.trace_size - ivec2(1));
		irrad_rgb = max(texelFetch(input_irrad, tp, 0).rgb, vec3(0.0));
		sh_dir = texelFetch(input_sh_dir, tp, 0);
	} else {
		// Full-resolution joint bilateral 2x2 upsample preserving silhouette & crease boundaries.
		vec2 inv_full = 1.0 / vec2(params.full_size);
		vec3 center_pos = reconstruct_view_pos((vec2(full_pixel) + 0.5) * inv_full, center_depth);
		float plane_eps = max(abs(center_pos.z) * 0.03, 0.015);

		vec2 half_coord = vec2(full_pixel) * 0.5;
		ivec2 base = ivec2(floor(half_coord));
		vec2 f = clamp(half_coord - vec2(base), vec2(0.0), vec2(1.0));

		vec3 rgb_sum = vec3(0.0);
		vec4 sh_sum = vec4(0.0);
		float w_sum = 0.0;
		vec3 best_rgb = vec3(0.0);
		vec4 best_sh = vec4(0.0);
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
				vec3 s_rgb = max(texelFetch(input_irrad, hp, 0).rgb, vec3(0.0));
				vec4 s_sh = texelFetch(input_sh_dir, hp, 0);

				float plane_dist = abs(dot(s_pos - center_pos, center_n));
				float w_z = exp(-plane_dist / plane_eps);
				float w_n = pow(max(dot(center_n, s_n), 0.0), 10.0);
				float w_bilin = ((dx == 0) ? (1.0 - f.x) : f.x) * ((dy == 0) ? (1.0 - f.y) : f.y);
				float geo_score = w_z * w_n;
				if (geo_score > best_score) {
					best_score = geo_score;
					best_rgb = s_rgb;
					best_sh = s_sh;
				}
				float w = w_bilin * geo_score;
				rgb_sum += s_rgb * w;
				sh_sum += s_sh * w;
				w_sum += w;
			}
		}

		if (w_sum > 1e-4) {
			irrad_rgb = rgb_sum / w_sum;
			sh_dir = sh_sum / w_sum;
		} else if (best_score >= 0.0) {
			irrad_rgb = best_rgb;
			sh_dir = best_sh;
		} else {
			ivec2 fallback_p = clamp(base, ivec2(0), params.trace_size - ivec2(1));
			irrad_rgb = max(texelFetch(input_irrad, fallback_p, 0).rgb, vec3(0.0));
			sh_dir = texelFetch(input_sh_dir, fallback_p, 0);
		}
	}

	// Non-negative SH L1 directional evaluation using full-res normal-mapped surface normal.
	// Regularized denominator prevents directional jitter in very dark indirect crevices.
	float l0 = max(sh_dir.w, 0.0) + 0.02;
	float l1_len = length(sh_dir.xyz);
	float sh_mod = 1.0;
	if (l1_len > 1e-5) {
		vec3 dom_dir = sh_dir.xyz / l1_len;
		float dir_strength = clamp(l1_len / l0, 0.0, 1.0);
		float ndotl_dom = clamp(dot(center_world_n, dom_dir), 0.0, 1.0);
		float lobe = clamp(0.35 + 0.98 * ndotl_dom, 0.25, 1.45);
		sh_mod = mix(1.0, lobe, dir_strength * 0.6);
	}

	vec3 final_gi = max(irrad_rgb * sh_mod * max(params.energy, 0.0), vec3(0.0));
	imageStore(output_gi_final, full_pixel, vec4(final_gi, 1.0));
}

#endif // MODE_RESOLVE
