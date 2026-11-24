#[compute]

#version 460

#VERSION_DEFINES

#if defined(MODE_RESTIR_SPATIAL) || defined(MODE_TRACE) || defined(MODE_SHARC_UPDATE)
#include "hwrt_scene_inc.glsl"
#endif

#ifdef MODE_SHARC_RESOLVE

layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;

#ifndef SHARC_CAPACITY
#define SHARC_CAPACITY 65536u
#endif

layout(set = 0, binding = 0, std430) restrict buffer SharcKeysBuffer {
	uint keys[];
}
sharc_keys;

layout(set = 0, binding = 1, std430) restrict buffer SharcAccumBuffer {
	uvec4 accum[];
}
sharc_accum;

layout(set = 0, binding = 2, std430) restrict buffer SharcResolvedBuffer {
	vec4 resolved[];
}
sharc_resolved;

layout(set = 0, binding = 3, std430) restrict buffer SharcMetaBuffer {
	uvec2 meta[]; // x = sample_count, y = stale_frames
}
sharc_meta;

void main() {
	uint idx = gl_GlobalInvocationID.x;
	if (idx >= SHARC_CAPACITY) {
		return;
	}

	uvec4 acc = sharc_accum.accum[idx];
	sharc_accum.accum[idx] = uvec4(0u);

	uint key = sharc_keys.keys[idx];
	if (key == 0u) {
		return;
	}

	uvec2 meta = sharc_meta.meta[idx];
	if (acc.w > 0u) {
		vec3 frame_rad = vec3(acc.xyz) / (float(acc.w) * 256.0);
		if (any(isnan(frame_rad)) || any(isinf(frame_rad))) {
			frame_rad = vec3(0.0);
		}
		vec4 prev = sharc_resolved.resolved[idx];
		if (any(isnan(prev.rgb)) || any(isinf(prev.rgb))) {
			prev = vec4(0.0);
		}
		float blend;
		if (meta.x == 0u || prev.a < 0.5) {
			blend = 1.0;
		} else if (meta.x < 16u) {
			float cur_w = float(acc.w);
			blend = clamp(cur_w / (float(meta.x) + cur_w), 0.08, 0.5);
		} else {
			float effective_prev = min(float(meta.x), 128.0);
			float cur_w = float(acc.w);
			blend = clamp(cur_w / (effective_prev + cur_w), 0.03, 0.12);
		}
		vec3 merged = max(mix(prev.rgb, frame_rad, blend), vec3(0.0));
		sharc_resolved.resolved[idx] = vec4(merged, 1.0);
		sharc_meta.meta[idx] = uvec2(min(meta.x + acc.w, 128u), 0u);
	} else {
		uint stale = meta.y + 1u;
		if (stale > 120u) {
			sharc_keys.keys[idx] = 0u;
			sharc_resolved.resolved[idx] = vec4(0.0);
			sharc_meta.meta[idx] = uvec2(0u);
		} else {
			sharc_meta.meta[idx] = uvec2(meta.x, stale);
		}
	}
}

#elif defined(MODE_RESTIR_TEMPORAL) || defined(MODE_RESTIR_SPATIAL)

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#define RT_PI 3.14159265359

struct GIReservoir {
	vec4 hit_pos_dist; // xyz = hit world pos (if w >= 0) or unit sky dir (if w < 0), w = hit_dist (< 0 means sky)
	vec4 hit_norm_w;   // xyz = hit world normal (if surface) or -sky_dir (if sky), w = W (contribution weight)
	vec4 rad_m;        // rgb = outgoing radiance Lo at sample point, w = M (effective sample count)
};

#ifdef MODE_RESTIR_TEMPORAL
layout(set = 0, binding = 0) uniform sampler2D depth_buffer;
layout(set = 0, binding = 1) uniform sampler2D normal_roughness_buffer;
layout(set = 0, binding = 2) uniform sampler2D prev_guides_buffer;
layout(set = 0, binding = 3, std430) restrict readonly buffer InitialReservoirBuffer {
	GIReservoir data[];
}
res_initial;
layout(set = 0, binding = 4, std430) restrict readonly buffer PrevReservoirBuffer {
	GIReservoir data[];
}
res_prev;
layout(set = 0, binding = 5, std430) restrict writeonly buffer OutReservoirBuffer {
	GIReservoir data[];
}
res_out;
layout(set = 0, binding = 6, std140) uniform ReSTIRParams {
#else // MODE_RESTIR_SPATIAL (Set 0 = HWRTScene, Set 1 = pass bindings)
layout(set = 1, binding = 0) uniform sampler2D depth_buffer;
layout(set = 1, binding = 1) uniform sampler2D normal_roughness_buffer;
layout(set = 1, binding = 2, std430) restrict readonly buffer TemporalReservoirBuffer {
	GIReservoir data[];
}
res_in;
layout(rgba16f, set = 1, binding = 3) uniform restrict writeonly image2D output_gi_irrad;
layout(rgba16f, set = 1, binding = 4) uniform restrict writeonly image2D output_gi_sh_dir;
layout(set = 1, binding = 5, std140) uniform ReSTIRParams {
#endif
	mat4 inv_projection;
	mat4 cam_transform;
	mat4 reprojection;
	mat4 prev_inv_projection;
	ivec2 trace_size;
	ivec2 full_size;
	float max_distance;
	float normal_bias;
	float firefly_clamp;
	uint frame_index;
	uint history_valid;
	uint half_res;
	uint pad0;
	uint pad1;
}
params;

uint pcg_next(inout uint state) {
	state = state * 747796405u + 2891336453u;
	uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
	return (word >> 22u) ^ word;
}

float rand01(inout uint state) {
	return float(pcg_next(state) >> 8u) * (1.0 / 16777216.0);
}

float rt_luma(vec3 c) {
	return dot(max(c, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));
}

vec3 clamp_firefly(vec3 c) {
	if (any(isnan(c)) || any(isinf(c))) {
		return vec3(0.0);
	}
	c = max(c, vec3(0.0));
	float lum = rt_luma(c);
	if (lum > params.firefly_clamp && lum > 1e-5) {
		c *= params.firefly_clamp / lum;
	}
	return c;
}

ivec2 to_full_pixel(ivec2 p) {
	return clamp((params.half_res != 0u) ? (p * 2) : p, ivec2(0), params.full_size - ivec2(1));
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

GIReservoir empty_reservoir() {
	GIReservoir r;
	r.hit_pos_dist = vec4(0.0);
	r.hit_norm_w = vec4(0.0);
	r.rad_m = vec4(0.0);
	return r;
}

// Target PDF p_hat_raw(x, s) = max(luma(Lo), 1e-4) * max(dot(N_x, w_s), 0)
float eval_target_pdf(vec3 world_pos, vec3 world_normal, GIReservoir s, out vec3 out_dir, out float out_cos) {
	if (s.rad_m.w <= 0.0) {
		out_dir = world_normal;
		out_cos = 0.0;
		return 0.0;
	}
	if (s.hit_pos_dist.w < 0.0) {
		out_dir = normalize(s.hit_pos_dist.xyz);
	} else {
		vec3 v = s.hit_pos_dist.xyz - world_pos;
		float len2 = dot(v, v);
		if (len2 < 1e-6) {
			out_dir = world_normal;
			out_cos = 0.0;
			return 0.0;
		}
		out_dir = v * inversesqrt(len2);
	}
	out_cos = max(dot(world_normal, out_dir), 0.0);
	if (out_cos <= 1e-4) {
		return 0.0;
	}
	return max(rt_luma(s.rad_m.rgb), 1e-4) * out_cos;
}

#ifdef MODE_RESTIR_TEMPORAL

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.trace_size))) {
		return;
	}
	uint idx = uint(pixel_pos.y) * uint(params.trace_size.x) + uint(pixel_pos.x);
	ivec2 full_pixel = to_full_pixel(pixel_pos);
	float depth = texelFetch(depth_buffer, full_pixel, 0).x;
	if (depth <= 0.0) {
		res_out.data[idx] = empty_reservoir();
		return;
	}

	vec2 inv_full = 1.0 / vec2(params.full_size);
	vec2 uv = (vec2(full_pixel) + 0.5) * inv_full;
	vec3 view_pos = reconstruct_view_pos(uv, depth);
	vec3 world_pos = (params.cam_transform * vec4(view_pos, 1.0)).xyz;
	vec3 view_n = normalize(texelFetch(normal_roughness_buffer, full_pixel, 0).xyz * 2.0 - 1.0);
	vec3 world_n = normalize(mat3(params.cam_transform) * view_n);

	GIReservoir cur = res_initial.data[idx];
	uint rng = (uint(pixel_pos.x) * 1973u + uint(pixel_pos.y) * 9277u + params.frame_index * 26699u) | 1u;

	vec3 cur_dir;
	float cur_cos;
	float cur_p = eval_target_pdf(world_pos, world_n, cur, cur_dir, cur_cos);
	float w_sum = (cur_p > 0.0 && cur.hit_norm_w.w > 0.0) ? (cur_p * cur.hit_norm_w.w * cur.rad_m.w) : 0.0;
	float m_sum = cur.rad_m.w;
	GIReservoir chosen = cur;
	float chosen_p = cur_p;

	if (params.history_valid != 0u) {
		vec4 cur_clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
		vec4 prev_clip = params.reprojection * cur_clip;
		if (prev_clip.w > 1e-5) {
			vec3 prev_ndc = prev_clip.xyz / prev_clip.w;
			vec2 surf_uv = prev_ndc.xy * 0.5 + 0.5;
			if (all(greaterThanEqual(surf_uv, vec2(0.0))) && all(lessThanEqual(surf_uv, vec2(1.0))) && prev_ndc.z > 0.0 && prev_ndc.z <= 1.0) {
				float expected_z = linearize_prev_depth(prev_ndc.z);

				// Pick the best matching integer reservoir in the 2x2 neighborhood (never interpolate reservoirs).
				// Exact inverse of full_pixel = tp * 2 so odd internal resolutions (e.g. DLSS 0.67x) have zero drift.
				vec2 fc = (params.half_res != 0u) ? ((surf_uv * vec2(params.full_size) - 0.5) * 0.5) : (surf_uv * vec2(params.full_size) - 0.5);
				ivec2 base_p = ivec2(floor(fc + 0.5));
				ivec2 best_p = ivec2(-1);
				float best_err = 1e9;
				for (int dy = 0; dy <= 1; dy++) {
					for (int dx = 0; dx <= 1; dx++) {
						ivec2 cand_p = clamp(ivec2(floor(fc)) + ivec2(dx, dy), ivec2(0), params.trace_size - ivec2(1));
						vec4 g = texelFetch(prev_guides_buffer, cand_p, 0);
						if (g.w <= 0.0) {
							continue;
						}
						float z_err = abs(expected_z - g.w) / max(expected_z, 0.05);
						float n_dot = dot(world_n, g.xyz);
						if (z_err <= 0.08 && n_dot >= 0.72) {
							float err = z_err + (1.0 - n_dot) * 0.25 + (cand_p == base_p ? 0.0 : 0.01);
							if (err < best_err) {
								best_err = err;
								best_p = cand_p;
							}
						}
					}
				}

				if (best_p.x >= 0) {
					uint prev_idx = uint(best_p.y) * uint(params.trace_size.x) + uint(best_p.x);
					GIReservoir prev_r = res_prev.data[prev_idx];
					// Cap temporal sample count so dynamic lights remain responsive while locking onto skylights.
					prev_r.rad_m.w = min(prev_r.rad_m.w, 20.0);
					if (prev_r.rad_m.w > 0.0 && prev_r.hit_norm_w.w > 0.0 && !isnan(prev_r.hit_norm_w.w) && !isinf(prev_r.hit_norm_w.w)) {
						vec3 prev_dir;
						float prev_cos;
						float prev_p = eval_target_pdf(world_pos, world_n, prev_r, prev_dir, prev_cos);
						if (prev_p > 0.0) {
							float w_prev = prev_p * prev_r.hit_norm_w.w * prev_r.rad_m.w;
							w_sum += w_prev;
							m_sum += prev_r.rad_m.w;
							if (rand01(rng) * w_sum <= w_prev) {
								chosen = prev_r;
								chosen_p = prev_p;
							}
						} else {
							m_sum += prev_r.rad_m.w;
						}
					}
				}
			}
		}
	}

	GIReservoir out_r = chosen;
	out_r.rad_m.w = min(m_sum, 24.0);
	if (chosen_p > 1e-6 && m_sum > 0.0) {
		out_r.hit_norm_w.w = clamp(w_sum / (m_sum * chosen_p), 0.0, 20.0);
	} else {
		out_r.hit_norm_w.w = 0.0;
	}
	res_out.data[idx] = out_r;
}

#else // MODE_RESTIR_SPATIAL

vec3 compute_ray_origin(vec3 world_pos, vec3 world_normal, float view_dist) {
	vec3 cam_pos = params.cam_transform[3].xyz;
	vec3 to_cam = cam_pos - world_pos;
	float cam_dist = length(to_cam);
	vec3 view_to_cam = (cam_dist > 1e-4) ? (to_cam / cam_dist) : world_normal;
	float normal_eps = clamp(view_dist * params.normal_bias, 0.002, 0.025);
	float view_eps = clamp(view_dist * 0.001, 0.001, 0.01);
	return world_pos + world_normal * normal_eps + view_to_cam * view_eps;
}

// Fast opaque visibility check prevents spatial reuse from leaking light through pillars, arches, or thin walls.
bool check_sample_visibility(vec3 origin, GIReservoir s) {
	vec3 dir;
	float max_t;
	if (s.hit_pos_dist.w < 0.0) {
		dir = normalize(s.hit_pos_dist.xyz);
		max_t = params.max_distance;
	} else {
		vec3 v = s.hit_pos_dist.xyz - origin;
		float dist = length(v);
		if (dist <= 0.04) {
			return true;
		}
		dir = v / dist;
		max_t = max(dist - 0.035, 0.005);
	}

	rayQueryEXT vis_rq;
	rayQueryInitializeEXT(
			vis_rq,
			hwrt_tlas,
			gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT,
			HWRT_MASK_OPAQUE_REFLECTION,
			origin,
			0.015,
			dir,
			max_t);
	while (rayQueryProceedEXT(vis_rq)) {
	}
	return (rayQueryGetIntersectionTypeEXT(vis_rq, true) == gl_RayQueryCommittedIntersectionNoneEXT);
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.trace_size))) {
		return;
	}

	ivec2 full_pixel = to_full_pixel(pixel_pos);
	float depth = texelFetch(depth_buffer, full_pixel, 0).x;
	if (depth <= 0.0) {
		imageStore(output_gi_irrad, pixel_pos, vec4(0.0));
		imageStore(output_gi_sh_dir, pixel_pos, vec4(0.0));
		return;
	}

	vec2 inv_full = 1.0 / vec2(params.full_size);
	vec2 uv = (vec2(full_pixel) + 0.5) * inv_full;
	vec3 view_pos = reconstruct_view_pos(uv, depth);
	vec3 world_pos = (params.cam_transform * vec4(view_pos, 1.0)).xyz;
	vec3 view_n = normalize(texelFetch(normal_roughness_buffer, full_pixel, 0).xyz * 2.0 - 1.0);
	vec3 world_n = normalize(mat3(params.cam_transform) * view_n);

	uint idx = uint(pixel_pos.y) * uint(params.trace_size.x) + uint(pixel_pos.x);
	GIReservoir center_r = res_in.data[idx];

	uint rng = (uint(pixel_pos.x) * 374761393u + uint(pixel_pos.y) * 668265263u + params.frame_index * 1442695041u) | 1u;

	vec3 center_dir;
	float center_cos;
	float center_p = eval_target_pdf(world_pos, world_n, center_r, center_dir, center_cos);
	float center_m = max(center_r.rad_m.w, 1.0);
	float w_sum = 0.0;
	float canonical_mis_sum = 0.0;
	int valid_neighbors = 0;
	GIReservoir chosen = empty_reservoir();
	float chosen_p = 0.0;
	vec3 chosen_dir = world_n;
	float chosen_cos = 0.0;
	bool borrowed = false;

	// Pairwise MIS spatial reuse (4 rotated taps per pixel): eliminates corner/pillar darkening bias
	// caused by asymmetric neighbor domains under constant 1/M weighting.
	float base_angle = rand01(rng) * (2.0 * RT_PI);
	float plane_eps = max(abs(view_pos.z) * 0.04, 0.025);
	const float radii[4] = float[4](3.0, 6.0, 10.0, 14.0);

	for (int i = 0; i < 4; i++) {
		float angle = base_angle + float(i) * (0.5 * RT_PI) + (rand01(rng) - 0.5) * 0.6;
		float r_px = radii[i] * (0.65 + 0.35 * rand01(rng));
		ivec2 n_pos = pixel_pos + ivec2(round(vec2(cos(angle), sin(angle)) * r_px));
		if (any(lessThan(n_pos, ivec2(0))) || any(greaterThanEqual(n_pos, params.trace_size))) {
			continue;
		}

		ivec2 n_full = to_full_pixel(n_pos);
		float n_depth = texelFetch(depth_buffer, n_full, 0).x;
		if (n_depth <= 0.0) {
			continue;
		}

		vec3 n_view_n = normalize(texelFetch(normal_roughness_buffer, n_full, 0).xyz * 2.0 - 1.0);
		if (dot(view_n, n_view_n) < 0.65) {
			continue;
		}
		vec3 n_view_pos = reconstruct_view_pos((vec2(n_full) + 0.5) * inv_full, n_depth);
		if (abs(dot(n_view_pos - view_pos, view_n)) > plane_eps) {
			continue;
		}

		uint n_idx = uint(n_pos.y) * uint(params.trace_size.x) + uint(n_pos.x);
		GIReservoir nr = res_in.data[n_idx];
		if (nr.rad_m.w <= 0.0 || nr.hit_norm_w.w <= 0.0 || isnan(nr.hit_norm_w.w) || isinf(nr.hit_norm_w.w)) {
			continue;
		}

		vec3 n_world_pos = (params.cam_transform * vec4(n_view_pos, 1.0)).xyz;
		vec3 n_world_n = normalize(mat3(params.cam_transform) * n_view_n);
		float n_m = min(nr.rad_m.w, 20.0);
		valid_neighbors++;

		// 1. Canonical sample evaluated at neighbor q_i -> updates canonical's Pairwise MIS weight.
		if (center_p > 0.0) {
			float j_x_to_q = 1.0;
			bool rev_valid = true;
			if (center_r.hit_pos_dist.w >= 0.0) {
				vec3 yc = center_r.hit_pos_dist.xyz;
				vec3 nyc = center_r.hit_norm_w.xyz;
				vec3 vc_x = yc - world_pos;
				vec3 vc_q = yc - n_world_pos;
				float dc_x2 = dot(vc_x, vc_x);
				float dc_q2 = dot(vc_q, vc_q);
				if (dc_x2 < 0.0025 || dc_q2 < 0.0025) {
					rev_valid = false;
				} else {
					float cos_cx = max(dot(nyc, -vc_x * inversesqrt(dc_x2)), 0.0);
					float cos_cq = max(dot(nyc, -vc_q * inversesqrt(dc_q2)), 0.0);
					if (cos_cx < 0.08 || cos_cq < 0.08) {
						rev_valid = false;
					} else {
						j_x_to_q = clamp((cos_cq / cos_cx) * (dc_x2 / dc_q2), 0.1, 2.5);
					}
				}
			}
			float p_c_at_q = 0.0;
			if (rev_valid) {
				vec3 tmp_dir;
				float tmp_cos;
				p_c_at_q = eval_target_pdf(n_world_pos, n_world_n, center_r, tmp_dir, tmp_cos) * j_x_to_q;
			}
			float denom_c = center_m * center_p + n_m * p_c_at_q;
			canonical_mis_sum += (denom_c > 1e-8) ? ((center_m * center_p) / denom_c) : 1.0;
		}

		// 2. Neighbor sample evaluated at canonical x -> forward Jacobian J_{q_i -> x} and Pairwise MIS weight.
		float jacobian = 1.0;
		bool fwd_valid = true;
		if (nr.hit_pos_dist.w >= 0.0) {
			vec3 y = nr.hit_pos_dist.xyz;
			vec3 ny = nr.hit_norm_w.xyz;
			vec3 v_q = y - n_world_pos;
			vec3 v_x = y - world_pos;
			float d_q2 = dot(v_q, v_q);
			float d_x2 = dot(v_x, v_x);
			if (d_q2 < 0.0025 || d_x2 < 0.0025) {
				fwd_valid = false;
			} else {
				float cos_phi_q = max(dot(ny, -v_q * inversesqrt(d_q2)), 0.0);
				float cos_phi_x = max(dot(ny, -v_x * inversesqrt(d_x2)), 0.0);
				if (cos_phi_q < 0.08 || cos_phi_x < 0.08) {
					fwd_valid = false;
				} else {
					jacobian = (cos_phi_x / cos_phi_q) * (d_q2 / d_x2);
					if (jacobian > 3.0 || jacobian < 0.1) {
						fwd_valid = false;
					} else {
						jacobian = clamp(jacobian, 0.1, 2.5);
					}
				}
			}
		}

		if (fwd_valid) {
			vec3 cand_dir;
			float cand_cos;
			float cand_p = eval_target_pdf(world_pos, world_n, nr, cand_dir, cand_cos);
			if (cand_p > 0.0) {
				vec3 own_dir;
				float own_cos;
				float p_n_at_q = eval_target_pdf(n_world_pos, n_world_n, nr, own_dir, own_cos);
				float p_i_at_x = cand_p * jacobian;
				float denom_i = n_m * p_n_at_q + center_m * p_i_at_x;
				float m_i = (denom_i > 1e-8) ? ((n_m * p_n_at_q) / denom_i) : 0.0;
				float w_cand = m_i * p_i_at_x * nr.hit_norm_w.w;
				if (w_cand > 0.0) {
					w_sum += w_cand;
					if (rand01(rng) * w_sum <= w_cand) {
						chosen = nr;
						chosen_p = cand_p;
						chosen_dir = cand_dir;
						chosen_cos = cand_cos;
						borrowed = true;
					}
				}
			}
		}
	}

	// Normalize neighbor Pairwise MIS weights by 1/(k+1) and merge the canonical reservoir.
	float inv_k = 1.0 / float(valid_neighbors + 1);
	w_sum *= inv_k;
	float m_c = (1.0 + canonical_mis_sum) * inv_k;
	float w_c = (center_p > 0.0 && center_r.hit_norm_w.w > 0.0) ? (m_c * center_p * center_r.hit_norm_w.w) : 0.0;
	if (w_c > 0.0) {
		w_sum += w_c;
		if (rand01(rng) * w_sum <= w_c) {
			chosen = center_r;
			chosen_p = center_p;
			chosen_dir = center_dir;
			chosen_cos = center_cos;
			borrowed = false;
		}
	}

	float final_w = 0.0;
	if (chosen_p > 1e-6 && w_sum > 0.0) {
		final_w = clamp(w_sum / chosen_p, 0.0, 20.0);
		if (borrowed) {
			vec3 ray_origin = compute_ray_origin(world_pos, world_n, length(view_pos));
			if (!check_sample_visibility(ray_origin, chosen)) {
				final_w = 0.0;
			}
		}
	}

	vec3 gi_rgb = clamp_firefly(chosen.rad_m.rgb * chosen_cos * final_w);
	float hit_dist = (chosen.hit_pos_dist.w < 0.0) ? params.max_distance : length(chosen.hit_pos_dist.xyz - world_pos);
	float lum = rt_luma(gi_rgb);

	imageStore(output_gi_irrad, pixel_pos, vec4(gi_rgb, clamp(hit_dist, 0.0, params.max_distance)));
	imageStore(output_gi_sh_dir, pixel_pos, vec4(chosen_dir * lum, lum));
}

#endif // MODE_RESTIR_TEMPORAL || MODE_RESTIR_SPATIAL

#else // MODE_TRACE || MODE_SHARC_UPDATE

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#ifndef RT_GI_MAX_LIGHTS
#define RT_GI_MAX_LIGHTS 16
#endif

#ifndef SHARC_CAPACITY
#define SHARC_CAPACITY 65536u
#endif
#define SHARC_MASK (SHARC_CAPACITY - 1u)
#define SHARC_MAX_PROBES 4u

#define RT_PI 3.14159265359

#define RT_GI_FLAG_HIT_SHADOWS (1u << 0)
#define RT_GI_FLAG_USE_AMBIENT_LIGHT (1u << 1)
#define RT_GI_FLAG_USE_AMBIENT_CUBEMAP (1u << 2)
#define RT_GI_FLAG_HALF_RES (1u << 3)
#define RT_GI_FLAG_MULTI_SCREEN (1u << 4)
#define RT_GI_FLAG_MULTI_SHARC (1u << 5)
#define RT_GI_FLAG_PREV_GI_VALID (1u << 6)

struct RTGILight {
	vec4 pos_or_dir;   // xyz = world dir to light (dir) or world pos (pos), w = type (0=dir, 1=omni, 2=spot, 3=area)
	vec4 color_range;  // rgb = linear color * energy * exposure, a = inv_radius
	vec4 spot_dir_cos; // xyz = world forward dir, w = cos_spot_angle
	vec4 params;       // x = attenuation, y = inv_spot_attenuation, z = casts_shadow, w = shadow_opacity
};

#ifdef MODE_TRACE
struct GIReservoir {
	vec4 hit_pos_dist;
	vec4 hit_norm_w;
	vec4 rad_m;
};
#endif

layout(set = 1, binding = 0) uniform sampler2D depth_buffer;
layout(set = 1, binding = 1) uniform sampler2D normal_roughness_buffer;
#ifdef MODE_OCTMAP_ARRAY
layout(set = 1, binding = 2) uniform sampler2DArray radiance_octmap;
#else
layout(set = 1, binding = 2) uniform sampler2D radiance_octmap;
#endif
layout(set = 1, binding = 3) uniform sampler2D prev_gi_buffer;
layout(set = 1, binding = 4) uniform sampler2D prev_guides_buffer;

#ifdef MODE_SHARC_UPDATE
layout(set = 1, binding = 5, std430) restrict buffer SharcKeysBuffer {
	uint keys[];
}
sharc_keys;

layout(set = 1, binding = 6, std430) restrict buffer SharcAccumBuffer {
	uvec4 accum[];
}
sharc_accum;
#else
layout(set = 1, binding = 5, std430) restrict readonly buffer SharcKeysBuffer {
	uint keys[];
}
sharc_keys;
#endif

layout(set = 1, binding = 7, std430) restrict readonly buffer SharcResolvedBuffer {
	vec4 resolved[];
}
sharc_resolved;

#ifdef MODE_TRACE
layout(set = 1, binding = 8, std430) restrict writeonly buffer OutReservoirBuffer {
	GIReservoir data[];
}
out_reservoir;
#endif

layout(set = 1, binding = 10, std140) uniform RTGITraceParams {
	mat4 inv_projection;
	mat4 cam_transform;
	mat4 prev_view_proj;
	mat4 prev_inv_projection;
	mat4 sky_inv_orientation;
	vec4 ambient_color_energy;     // rgb = linear ambient * energy, a = bg_energy_multiplier
	vec4 reflection_color_sky_mix; // rgb = unused, a = ambient_color_sky_mix
	vec4 sky_params;               // x = border_size, y = max_roughness_lod, z = ibl_exposure_norm, w = emissive_exposure_norm
	ivec2 trace_size;
	ivec2 full_size;
	ivec2 sharc_grid_size;
	float max_distance;
	float normal_bias;
	float bounce_energy;
	float sharc_cell_size;
	float firefly_clamp;
	uint sample_count;
	uint frame_index;
	uint flags;
	uint light_count;
	uint pad0;
	RTGILight lights[RT_GI_MAX_LIGHTS];
}
params;

float rt_luma(vec3 c) {
	return dot(max(c, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));
}

vec3 clamp_firefly(vec3 c) {
	if (any(isnan(c)) || any(isinf(c))) {
		return vec3(0.0);
	}
	c = max(c, vec3(0.0));
	float lum = rt_luma(c);
	if (lum > params.firefly_clamp && lum > 1e-5) {
		c *= params.firefly_clamp / lum;
	}
	return c;
}

vec3 reconstruct_view_pos(vec2 uv, float depth) {
	vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 view_h = params.inv_projection * clip;
	return view_h.xyz / view_h.w;
}

float linearize_prev_depth(float depth) {
	vec4 v = params.prev_inv_projection * vec4(0.0, 0.0, depth, 1.0);
	return abs(v.z / v.w);
}

// Burley (2020) Practical Hash-based Owen-Scrambled 2D Sobol Sampler:
// Optimal O(1/N) temporal equidistribution with 100% uncorrelated per-pixel scrambling (zero phase drift!).
uint pcg_hash(uint v) {
	uint state = v * 747796405u + 2891336453u;
	uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
	return (word >> 22u) ^ word;
}

uint sobol_dim1(uint n) {
	uint r = 0u;
	uint v = 0x80000000u;
	while (n != 0u) {
		if ((n & 1u) != 0u) {
			r ^= v;
		}
		n >>= 1u;
		v ^= v >> 1u;
	}
	return r;
}

uint owen_scramble_burley(uint x, uint seed) {
	x = bitfieldReverse(x);
	x ^= x * 0x3d20adeau;
	x += seed;
	x *= (seed >> 16u) | 1u;
	x ^= x * 0x05526c56u;
	x ^= x * 0x53a22864u;
	return bitfieldReverse(x);
}

vec2 sample_sobol_2d(ivec2 pixel_pos, uint sample_idx, uint total_samples, uint frame) {
	uint p_hash = pcg_hash(uint(pixel_pos.x) ^ pcg_hash(uint(pixel_pos.y) + 0x9e3779b9u));
	uint n = (frame & 4095u) * total_samples + sample_idx;
	uint s0 = bitfieldReverse(n);
	uint s1 = sobol_dim1(n);
	uint x = owen_scramble_burley(s0, pcg_hash(p_hash ^ 0x1b873593u));
	uint y = owen_scramble_burley(s1, pcg_hash(p_hash ^ 0x85ebca6bu));
	return vec2(float(x >> 8u), float(y >> 8u)) * (1.0 / 16777216.0);
}

vec2 map_square_to_disk_concentric(vec2 u) {
	vec2 offset = 2.0 * u - 1.0;
	if (offset.x == 0.0 && offset.y == 0.0) {
		return vec2(0.0);
	}
	float r;
	float theta;
	if (abs(offset.x) > abs(offset.y)) {
		r = offset.x;
		theta = (RT_PI * 0.25) * (offset.y / offset.x);
	} else {
		r = offset.y;
		theta = (RT_PI * 0.5) - (RT_PI * 0.25) * (offset.x / offset.y);
	}
	return r * vec2(cos(theta), sin(theta));
}

void build_onb(vec3 n, out vec3 tangent, out vec3 bitangent) {
	vec3 up = abs(n.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
	tangent = normalize(cross(up, n));
	bitangent = cross(n, tangent);
}

vec3 sample_cosine_hemisphere(vec3 n, vec2 u) {
	vec2 disk = map_square_to_disk_concentric(u) * 0.995;
	float z = sqrt(max(1.0 - dot(disk, disk), 0.001));
	vec3 t, b;
	build_onb(n, t, b);
	return normalize(t * disk.x + b * disk.y + n * z);
}

vec2 dir_to_oct_uv(vec3 n) {
	vec3 p = n / max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6);
	vec2 uv = p.xy;
	if (p.z < 0.0) {
		vec2 s = vec2(uv.x >= 0.0 ? 1.0 : -1.0, uv.y >= 0.0 ? 1.0 : -1.0);
		uv = (1.0 - abs(uv.yx)) * s;
	}
	uv = uv * 0.5 + 0.5;
	float border = params.sky_params.x;
	return uv * (1.0 - border * 2.0) + border;
}

vec3 sample_radiance_octmap(vec3 world_dir, float roughness_val) {
	vec3 sky_dir = normalize((params.sky_inv_orientation * vec4(world_dir, 0.0)).xyz);
	vec2 oct_uv = dir_to_oct_uv(sky_dir);
	float max_lod = params.sky_params.y;
	float lod = clamp(sqrt(clamp(roughness_val, 0.0, 1.0)) * max_lod, 0.0, max_lod);

#ifdef MODE_OCTMAP_ARRAY
	float layer_lo = floor(lod);
	float layer_hi = min(layer_lo + 1.0, max_lod);
	float frac = lod - layer_lo;
	vec3 a = textureLod(radiance_octmap, vec3(oct_uv, layer_lo), 0.0).rgb;
	vec3 b = textureLod(radiance_octmap, vec3(oct_uv, layer_hi), 0.0).rgb;
	return mix(a, b, frac);
#else
	return textureLod(radiance_octmap, oct_uv, lod).rgb;
#endif
}

vec3 evaluate_sky_gi(vec3 world_dir) {
	if (!bool(params.flags & RT_GI_FLAG_USE_AMBIENT_LIGHT)) {
		return vec3(0.0);
	}
	vec3 amb = params.ambient_color_energy.rgb;
	if (bool(params.flags & RT_GI_FLAG_USE_AMBIENT_CUBEMAP)) {
		// Medium roughness mip keeps crisp directional sky hues while preventing sun-disk fireflies.
		vec3 sky_rad = sample_radiance_octmap(world_dir, 0.45) * params.sky_params.z * params.ambient_color_energy.a;
		amb = mix(amb, sky_rad, params.reflection_color_sky_mix.a);
	}
	return max(amb, vec3(0.0));
}

// --- SHaRC World-Space Cascaded Spatial Hash Radiance Cache ---

uint hash_u32(uint x) {
	x ^= x >> 16u;
	x *= 0x7feb352du;
	x ^= x >> 15u;
	x *= 0x846ca68bu;
	x ^= x >> 16u;
	return x;
}

uint sharc_quantize_normal(vec3 n) {
	vec3 an = abs(n);
	if (an.x >= an.y && an.x >= an.z) {
		return (n.x >= 0.0) ? 0u : 1u;
	} else if (an.y >= an.z) {
		return (n.y >= 0.0) ? 2u : 3u;
	} else {
		return (n.z >= 0.0) ? 4u : 5u;
	}
}

void sharc_compute_hash(vec3 world_pos, vec3 world_normal, out uint out_slot, out uint out_checksum) {
	vec3 cam_pos = params.cam_transform[3].xyz;
	float dist = length(world_pos - cam_pos);
	float base_cell = max(params.sharc_cell_size, 0.05);
	uint level = uint(clamp(floor(log2(max(dist / (base_cell * 12.0), 1.0))), 0.0, 6.0));
	float voxel_size = base_cell * exp2(float(level));
	ivec3 cell = ivec3(floor(world_pos / voxel_size));
	uint nface = sharc_quantize_normal(world_normal);

	uint hx = hash_u32(uint(cell.x) ^ (level * 0x9e3779b9u));
	uint hy = hash_u32(uint(cell.y) ^ (nface * 0x85ebca6bu));
	uint hz = hash_u32(uint(cell.z) ^ 0xc2b2ae35u);

	uint h0 = hash_u32(hx ^ (hy * 0x27d4eb2du) ^ (hz * 0x165667b1u));
	uint h1 = hash_u32((hx * 0x85ebca6bu) ^ hy ^ (hz * 0x9e3779b9u) ^ (level << 3u) ^ nface);

	out_slot = h0 & SHARC_MASK;
	out_checksum = h1 | 1u; // Guaranteed non-zero.
}

bool sharc_query(vec3 world_pos, vec3 world_normal, out vec3 out_irrad) {
	uint base_slot, checksum;
	sharc_compute_hash(world_pos, world_normal, base_slot, checksum);
	// Scan all SHARC_MAX_PROBES slots without breaking on 0u: stale slot eviction resets keys to 0u
	// and breaking early would hide still-valid keys hashed into later probe slots.
	for (uint p = 0u; p < SHARC_MAX_PROBES; p++) {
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

#ifdef MODE_SHARC_UPDATE
void sharc_deposit(vec3 world_pos, vec3 world_normal, vec3 irradiance) {
	if (any(isnan(irradiance)) || any(isinf(irradiance))) {
		return;
	}
	vec3 clamped = clamp(irradiance, vec3(0.0), vec3(min(params.firefly_clamp, 32.0)));
	uint base_slot, checksum;
	sharc_compute_hash(world_pos, world_normal, base_slot, checksum);
	uvec3 q = uvec3(clamped * 256.0 + 0.5);

	// First check if this key already exists in any probe slot so eviction never creates duplicate keys.
	for (uint p = 0u; p < SHARC_MAX_PROBES; p++) {
		uint slot = (base_slot + p) & SHARC_MASK;
		if (sharc_keys.keys[slot] == checksum) {
			atomicAdd(sharc_accum.accum[slot].x, q.x);
			atomicAdd(sharc_accum.accum[slot].y, q.y);
			atomicAdd(sharc_accum.accum[slot].z, q.z);
			atomicAdd(sharc_accum.accum[slot].w, 1u);
			return;
		}
	}

	for (uint p = 0u; p < SHARC_MAX_PROBES; p++) {
		uint slot = (base_slot + p) & SHARC_MASK;
		uint prev = atomicCompSwap(sharc_keys.keys[slot], 0u, checksum);
		if (prev == 0u || prev == checksum) {
			atomicAdd(sharc_accum.accum[slot].x, q.x);
			atomicAdd(sharc_accum.accum[slot].y, q.y);
			atomicAdd(sharc_accum.accum[slot].z, q.z);
			atomicAdd(sharc_accum.accum[slot].w, 1u);
			return;
		}
	}
}
#endif

// --- Ray Query Helpers ---

float compute_radial_attenuation(float dist, float inv_range, float decay) {
	float nd = dist * inv_range;
	nd *= nd;
	nd *= nd;
	nd = max(1.0 - nd, 0.0);
	nd *= nd;
	return nd * pow(max(dist, 0.0001), -decay);
}

float trace_hit_shadow(vec3 origin, vec3 dir, float max_t) {
	rayQueryEXT shadow_rq;
	rayQueryInitializeEXT(
			shadow_rq,
			hwrt_tlas,
			gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT,
			HWRT_MASK_OPAQUE_SHADOW,
			origin,
			0.003,
			dir,
			max_t);
	while (rayQueryProceedEXT(shadow_rq)) {
	}
	return (rayQueryGetIntersectionTypeEXT(shadow_rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) ? 1.0 : 0.0;
}

vec3 evaluate_direct_diffuse(vec3 hit_pos, vec3 hit_normal) {
	bool do_hit_shadows = bool(params.flags & RT_GI_FLAG_HIT_SHADOWS);
	vec3 total_diffuse = vec3(0.0);

	for (uint i = 0u; i < params.light_count; i++) {
		RTGILight l = params.lights[i];
		uint ltype = uint(l.pos_or_dir.w + 0.5);

		vec3 light_dir;
		float atten = 1.0;
		float shadow_dist = params.max_distance;

		if (ltype == 0u) {
			light_dir = normalize(l.pos_or_dir.xyz);
		} else {
			vec3 to_light = l.pos_or_dir.xyz - hit_pos;
			float dist = length(to_light);
			if (dist <= 1e-4) {
				continue;
			}
			float inv_range = l.color_range.a;
			if (dist * inv_range >= 1.0) {
				continue;
			}
			light_dir = to_light / dist;
			atten = compute_radial_attenuation(dist, inv_range, l.params.x);
			if (ltype == 2u) {
				float cos_angle = dot(-light_dir, normalize(l.spot_dir_cos.xyz));
				float scos = l.spot_dir_cos.w;
				if (cos_angle <= scos) {
					continue;
				}
				float spot_t = clamp((cos_angle - scos) / max(1.0 - scos, 1e-4), 0.0, 1.0);
				atten *= pow(spot_t, 1.0 / max(l.params.y, 1e-4));
			}
			shadow_dist = max(dist - 0.01, 0.003);
		}

		float ndotl = dot(hit_normal, light_dir);
		if (ndotl <= 0.0 || atten <= 1e-5) {
			continue;
		}

		float shadow = 1.0;
		if (do_hit_shadows && l.params.z > 0.5 && l.params.w > 0.001) {
			float vis = trace_hit_shadow(hit_pos + hit_normal * 0.02, light_dir, shadow_dist);
			shadow = mix(1.0, vis, l.params.w);
			if (shadow <= 1e-4) {
				continue;
			}
		}

		total_diffuse += (l.color_range.rgb / RT_PI) * (ndotl * atten * shadow);
	}

	return total_diffuse;
}

bool query_screen_space_feedback(vec3 world_pos, vec3 world_normal, out vec3 out_irrad) {
	if (!bool(params.flags & RT_GI_FLAG_PREV_GI_VALID)) {
		out_irrad = vec3(0.0);
		return false;
	}
	vec4 prev_clip = params.prev_view_proj * vec4(world_pos, 1.0);
	if (prev_clip.w <= 1e-5) {
		out_irrad = vec3(0.0);
		return false;
	}
	vec3 prev_ndc = prev_clip.xyz / prev_clip.w;
	vec2 prev_uv = prev_ndc.xy * 0.5 + 0.5;
	if (any(lessThan(prev_uv, vec2(0.0))) || any(greaterThan(prev_uv, vec2(1.0))) || prev_ndc.z <= 0.0 || prev_ndc.z > 1.0) {
		out_irrad = vec3(0.0);
		return false;
	}
	float expected_z = linearize_prev_depth(prev_ndc.z);
	vec4 prev_guide = textureLod(prev_guides_buffer, prev_uv, 0.0);
	float prev_z = prev_guide.w;
	if (prev_z <= 0.0) {
		out_irrad = vec3(0.0);
		return false;
	}
	float z_diff = abs(expected_z - prev_z) / max(expected_z, 0.1);
	if (z_diff > 0.12 || dot(world_normal, prev_guide.xyz) < 0.35) {
		out_irrad = vec3(0.0);
		return false;
	}
	out_irrad = max(textureLod(prev_gi_buffer, prev_uv, 0.0).rgb, vec3(0.0));
	return true;
}

struct GIHitInfo {
	bool hit;
	float t;
	vec3 world_pos;
	vec3 world_normal;
	vec3 albedo;
	vec3 emission;
	float metallic;
};

GIHitInfo trace_gi_ray(vec3 origin, vec3 dir, float t_min, float t_max) {
	GIHitInfo info;
	info.hit = false;
	info.t = t_max;
	info.world_pos = origin + dir * t_max;
	info.world_normal = -dir;
	info.albedo = vec3(0.0);
	info.emission = vec3(0.0);
	info.metallic = 0.0;

	rayQueryEXT rq;
	rayQueryInitializeEXT(rq, hwrt_tlas, gl_RayFlagsNoneEXT, HWRT_MASK_OPAQUE_REFLECTION, origin, t_min, dir, t_max);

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
				}
				continue;
			}

			rayQueryConfirmIntersectionEXT(rq);
		}
	}

	if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
		info.hit = true;
		info.t = rayQueryGetIntersectionTEXT(rq, true);
		info.world_pos = origin + dir * info.t;

		uint inst_idx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
		uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(rq, true);
		vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, true);
		mat4x3 w2o = rayQueryGetIntersectionWorldToObjectEXT(rq, true);

		HWRTInstanceData inst = hwrt_instances.data[inst_idx];
		HWRTMaterialData mat = hwrt_materials.data[inst.material_index];
		uvec3 tri = hwrt_fetch_triangle_indices(inst, prim_id);

		info.world_normal = hwrt_fetch_triangle_world_normal(inst, tri, w2o, dir);

		vec4 albedo_rgba;
		vec3 emission_rgb;
		float roughness;
		float metallic;
		hwrt_evaluate_surface_material(inst, mat, tri, bary, albedo_rgba, emission_rgb, roughness, metallic);

		info.albedo = clamp(albedo_rgba.rgb, vec3(0.0), vec3(1.0));
		info.emission = max(emission_rgb, vec3(0.0)) * params.sky_params.w;
		info.metallic = metallic;
	}

	return info;
}

vec3 compute_ray_origin(vec3 world_pos, vec3 world_normal, float view_dist) {
	vec3 cam_pos = params.cam_transform[3].xyz;
	vec3 to_cam = cam_pos - world_pos;
	float cam_dist = length(to_cam);
	vec3 view_to_cam = (cam_dist > 1e-4) ? (to_cam / cam_dist) : world_normal;
	float normal_eps = clamp(view_dist * params.normal_bias, 0.002, 0.025);
	float view_eps = clamp(view_dist * 0.001, 0.001, 0.01);
	return world_pos + world_normal * normal_eps + view_to_cam * view_eps;
}

#ifdef MODE_SHARC_UPDATE

void main() {
	ivec2 grid_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(grid_pos, params.sharc_grid_size))) {
		return;
	}

	uint j = params.frame_index & 15u;
	ivec2 jitter = ivec2(int(j & 3u), int(j >> 2u));
	ivec2 full_pixel = clamp(grid_pos * 4 + jitter, ivec2(0), params.full_size - ivec2(1));

	float depth = texelFetch(depth_buffer, full_pixel, 0).x;
	if (depth <= 0.0) {
		return;
	}

	vec2 uv = (vec2(full_pixel) + 0.5) / vec2(params.full_size);
	vec3 view_pos = reconstruct_view_pos(uv, depth);
	vec3 world_pos = (params.cam_transform * vec4(view_pos, 1.0)).xyz;

	vec4 nr = texelFetch(normal_roughness_buffer, full_pixel, 0);
	vec3 view_normal = nr.xyz * 2.0 - 1.0;
	float n_len = length(view_normal);
	view_normal = (n_len > 1e-4) ? (view_normal / n_len) : vec3(0.0, 0.0, 1.0);
	vec3 world_normal = normalize(mat3(params.cam_transform) * view_normal);

	vec3 ray_origin = compute_ray_origin(world_pos, world_normal, length(view_pos));
	vec2 u1 = sample_sobol_2d(grid_pos, 0u, 2u, params.frame_index + 37u);
	vec3 dir1 = sample_cosine_hemisphere(world_normal, u1);

	GIHitInfo h1 = trace_gi_ray(ray_origin, dir1, 0.01, params.max_distance);
	if (!h1.hit) {
		vec3 sky_rad = clamp_firefly(evaluate_sky_gi(dir1));
		sharc_deposit(world_pos, world_normal, sky_rad);
		return;
	}

	vec2 u2 = sample_sobol_2d(grid_pos, 1u, 2u, params.frame_index + 91u);
	vec3 dir2 = sample_cosine_hemisphere(h1.world_normal, u2);
	GIHitInfo h2 = trace_gi_ray(h1.world_pos + h1.world_normal * 0.015, dir2, 0.01, params.max_distance);

	float rec_bounce = min(params.bounce_energy, 0.95);
	vec3 incoming_at_h1;
	if (!h2.hit) {
		incoming_at_h1 = evaluate_sky_gi(dir2);
	} else {
		vec3 direct2 = evaluate_direct_diffuse(h2.world_pos, h2.world_normal);
		vec3 cached2 = vec3(0.0);
		sharc_query(h2.world_pos, h2.world_normal, cached2);
		vec3 diff2 = min(h2.albedo * (1.0 - h2.metallic), vec3(0.85));
		incoming_at_h1 = h2.emission + diff2 * (direct2 + rec_bounce * cached2);
	}
	incoming_at_h1 = clamp_firefly(incoming_at_h1);

	sharc_deposit(h1.world_pos, h1.world_normal, incoming_at_h1);

	vec3 direct1 = evaluate_direct_diffuse(h1.world_pos, h1.world_normal);
	vec3 diff1 = min(h1.albedo * (1.0 - h1.metallic), vec3(0.85));
	vec3 incoming_at_p = clamp_firefly(h1.emission + diff1 * (direct1 + rec_bounce * incoming_at_h1));
	sharc_deposit(world_pos, world_normal, incoming_at_p);
}

#endif // MODE_SHARC_UPDATE

#ifdef MODE_TRACE

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.trace_size))) {
		return;
	}

	uint idx = uint(pixel_pos.y) * uint(params.trace_size.x) + uint(pixel_pos.x);
	ivec2 full_pixel = clamp(bool(params.flags & RT_GI_FLAG_HALF_RES) ? (pixel_pos * 2) : pixel_pos, ivec2(0), params.full_size - ivec2(1));
	float depth = texelFetch(depth_buffer, full_pixel, 0).x;
	if (depth <= 0.0) {
		GIReservoir empty_r;
		empty_r.hit_pos_dist = vec4(0.0);
		empty_r.hit_norm_w = vec4(0.0);
		empty_r.rad_m = vec4(0.0);
		out_reservoir.data[idx] = empty_r;
		return;
	}

	vec2 uv = (vec2(full_pixel) + 0.5) / vec2(params.full_size);
	vec3 view_pos = reconstruct_view_pos(uv, depth);
	vec3 world_pos = (params.cam_transform * vec4(view_pos, 1.0)).xyz;

	vec4 nr = texelFetch(normal_roughness_buffer, full_pixel, 0);
	vec3 view_normal = nr.xyz * 2.0 - 1.0;
	float n_len = length(view_normal);
	view_normal = (n_len > 1e-4) ? (view_normal / n_len) : vec3(0.0, 0.0, 1.0);
	vec3 world_normal = normalize(mat3(params.cam_transform) * view_normal);

	vec3 ray_origin = compute_ray_origin(world_pos, world_normal, length(view_pos));
	uint samples = max(params.sample_count, 1u);
	bool use_sharc = bool(params.flags & RT_GI_FLAG_MULTI_SHARC);
	bool use_screen = bool(params.flags & RT_GI_FLAG_MULTI_SCREEN);

	uint rng = pcg_hash(uint(pixel_pos.x) * 1973u + uint(pixel_pos.y) * 9277u + params.frame_index * 26699u);
	float w_sum = 0.0;
	vec4 chosen_pos_dist = vec4(world_normal, -1.0);
	vec3 chosen_norm = -world_normal;
	vec3 chosen_rad = vec3(0.0);
	float chosen_cos = 1.0;

	for (uint s = 0u; s < samples; s++) {
		vec2 u = sample_sobol_2d(pixel_pos, s, samples, params.frame_index);
		vec3 dir = sample_cosine_hemisphere(world_normal, u);
		float cos_x = max(dot(world_normal, dir), 1e-4);

		GIHitInfo h = trace_gi_ray(ray_origin, dir, 0.01, params.max_distance);
		vec3 rad;
		vec4 pos_dist;
		vec3 hit_n;
		if (!h.hit) {
			rad = evaluate_sky_gi(dir);
			pos_dist = vec4(dir, -1.0); // Negative w tags sky direction at infinity.
			hit_n = -dir;
		} else {
			vec3 direct_diff = evaluate_direct_diffuse(h.world_pos, h.world_normal);
			vec3 multi_indirect = vec3(0.0);
			if (use_sharc) {
				if (!sharc_query(h.world_pos, h.world_normal, multi_indirect)) {
					query_screen_space_feedback(h.world_pos, h.world_normal, multi_indirect);
				}
			} else if (use_screen) {
				query_screen_space_feedback(h.world_pos, h.world_normal, multi_indirect);
			}
			vec3 diffuse_albedo = h.albedo * (1.0 - h.metallic);
			rad = h.emission + diffuse_albedo * (direct_diff + params.bounce_energy * multi_indirect);
			pos_dist = vec4(h.world_pos, h.t);
			hit_n = h.world_normal;
		}

		rad = clamp_firefly(rad);
		// Evaluate target cosine from the same unbiased `world_pos` reference used by ReSTIR passes,
		// preventing near-corner cosine mismatch when `ray_origin` offset shifts short hits.
		float eval_cos = cos_x;
		if (h.hit) {
			vec3 v_surf = h.world_pos - world_pos;
			float len2 = dot(v_surf, v_surf);
			eval_cos = (len2 > 1e-6) ? max(dot(world_normal, v_surf * inversesqrt(len2)), 0.0) : 0.0;
		}
		float cos_ratio = clamp(eval_cos / cos_x, 0.0, 2.0);
		float wi = (eval_cos > 1e-4) ? (max(rt_luma(rad), 1e-4) * cos_ratio) : 0.0;
		w_sum += wi;
		rng = pcg_hash(rng);
		float r = float(rng >> 8u) * (1.0 / 16777216.0);
		if ((s == 0u && wi > 0.0) || (w_sum > 0.0 && r * w_sum <= wi)) {
			chosen_pos_dist = pos_dist;
			chosen_norm = hit_n;
			chosen_rad = rad;
			chosen_cos = eval_cos;
		}
	}

	float chosen_p = (chosen_cos > 1e-4) ? (max(rt_luma(chosen_rad), 1e-4) * chosen_cos) : 0.0;
	float final_w = (chosen_p > 1e-6 && w_sum > 0.0) ? clamp(w_sum / (float(samples) * chosen_p), 0.0, 20.0) : 0.0;

	GIReservoir out_r;
	out_r.hit_pos_dist = chosen_pos_dist;
	out_r.hit_norm_w = vec4(chosen_norm, final_w);
	out_r.rad_m = vec4(chosen_rad, float(samples));
	out_reservoir.data[idx] = out_r;
}

#endif // MODE_TRACE

#endif // !MODE_SHARC_RESOLVE && !MODE_RESTIR_*
