#[compute]

#version 460

#VERSION_DEFINES

#include "hwrt_scene_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#define RT_LIGHT_DIRECTIONAL 0u
#define RT_LIGHT_OMNI 1u
#define RT_LIGHT_SPOT 2u
#define RT_LIGHT_AREA 3u

#define RT_SHADOW_FLAG_COLORED_TRANSLUCENT (1u << 0)
#define RT_SHADOW_FLAG_ORTHOGONAL (1u << 1)

#define M_PI 3.14159265359
#define M_TAU 6.28318530718

layout(set = 1, binding = 0) uniform sampler2D depth_buffer;
layout(set = 1, binding = 1) uniform sampler2D normal_roughness_buffer;
layout(rgba16f, set = 1, binding = 2) uniform restrict writeonly image2D output_shadow;

layout(set = 1, binding = 3, std140) uniform RTShadowParams {
	mat4 inv_projection;
	mat4 cam_transform;
	vec4 light_pos_or_dir;   // xyz = world pos (local) or world dir toward light (directional)
	vec4 light_dir_spot;     // xyz = world forward dir (spot/area), w = cos_spot_angle
	vec4 light_area_u;       // xyz = area half-width vec, w = range
	vec4 light_area_v;       // xyz = area half-height vec, w = radius (local) or tan(half_angle) (directional)
	ivec2 screen_size;
	uint light_type;
	uint flags;
	uint sample_count;
	uint max_translucent_bounces;
	uint frame_index;
	float normal_bias;
}
params;

vec3 reconstruct_view_pos(vec2 uv, float depth) {
	vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 view_h = params.inv_projection * clip;
	return view_h.xyz / view_h.w;
}

// Interleaved Gradient Noise + Martin Roberts R2 2D low-discrepancy sequence + Shirley-Chiu concentric disk mapping.
// Gives decorrelated, uniform 2D disk coverage across consecutive frames at 1 SPP without low-frequency boiling.
float ign(vec2 p) {
	const vec3 magic = vec3(0.06711056, 0.00583715, 52.9829189);
	return fract(magic.z * fract(dot(p, magic.xy)));
}

vec2 sample_unit_square_r2(ivec2 pixel_pos, uint sample_idx, uint total_samples, uint frame) {
	uint n = (frame & 255u) * total_samples + sample_idx;
	vec2 p = vec2(pixel_pos);
	vec2 spatial = vec2(ign(p), ign(vec2(p.y * 1.13 + 17.0, p.x * 0.91 + 31.0)));
	const vec2 r2_alpha = vec2(0.7548776662466927, 0.5698402909980532);
	return fract(spatial + r2_alpha * float(n + 1u));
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
		theta = (M_PI * 0.25) * (offset.y / offset.x);
	} else {
		r = offset.y;
		theta = (M_PI * 0.5) - (M_PI * 0.25) * (offset.x / offset.y);
	}
	return r * vec2(cos(theta), sin(theta));
}

vec2 sample_disk_r2(ivec2 pixel_pos, uint sample_idx, uint total_samples, uint frame) {
	return map_square_to_disk_concentric(sample_unit_square_r2(pixel_pos, sample_idx, total_samples, frame));
}

void build_onb(vec3 n, out vec3 tangent, out vec3 bitangent) {
	vec3 up = abs(n.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
	tangent = normalize(cross(up, n));
	bitangent = cross(n, tangent);
}

vec3 trace_shadow_ray(vec3 origin, vec3 dir, float t_min, float t_max, uint cull_mask, bool allow_colored) {
	vec3 transmittance = vec3(1.0);
	uint translucent_hits = 0u;

	rayQueryEXT rq;
	rayQueryInitializeEXT(rq, hwrt_tlas, gl_RayFlagsNoneEXT, cull_mask, origin, t_min, dir, t_max);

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

			if (allow_colored && bool(mat.flags & HWRT_MAT_FLAG_TRANSPARENT)) {
				if (translucent_hits < params.max_translucent_bounces) {
					uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
					vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
					vec4 color_alpha = hwrt_evaluate_albedo_alpha(inst, mat, prim_id, bary);
					float alpha = clamp(color_alpha.a, 0.0, 1.0);
					vec3 tint = clamp(color_alpha.rgb, vec3(0.0), vec3(1.0)) * clamp(mat.uv1_offset_trans.w, 0.0, 1.0);
					vec3 filtered = mix(vec3(1.0), tint, alpha);
					transmittance *= filtered;
					translucent_hits++;
					if (max(transmittance.r, max(transmittance.g, transmittance.b)) < 0.004) {
						rayQueryConfirmIntersectionEXT(rq);
						rayQueryTerminateEXT(rq);
					}
				}
				continue;
			}

			// Fallback opaque non-opaque geometry.
			rayQueryConfirmIntersectionEXT(rq);
			rayQueryTerminateEXT(rq);
		}
	}

	if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
		return vec3(0.0);
	}

	return transmittance;
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	float depth = texelFetch(depth_buffer, pixel_pos, 0).x;
	// Reverse-Z: depth == 0.0 is sky / far plane.
	if (depth <= 0.0) {
		imageStore(output_shadow, pixel_pos, vec4(1.0));
		return;
	}

	vec2 uv = (vec2(pixel_pos) + 0.5) / vec2(params.screen_size);
	vec3 view_pos = reconstruct_view_pos(uv, depth);
	vec3 world_pos = (params.cam_transform * vec4(view_pos, 1.0)).xyz;

	vec4 nr = texelFetch(normal_roughness_buffer, pixel_pos, 0);
	vec3 view_normal = nr.xyz * 2.0 - 1.0;
	float n_len = length(view_normal);
	view_normal = (n_len > 1e-4) ? (view_normal / n_len) : vec3(0.0, 0.0, 1.0);
	vec3 world_normal = normalize(mat3(params.cam_transform) * view_normal);

	float view_dist = length(view_pos);
	float origin_bias = max(0.002, view_dist * params.normal_bias);
	vec3 ray_origin = world_pos + world_normal * origin_bias;

	bool allow_colored = bool(params.flags & RT_SHADOW_FLAG_COLORED_TRANSLUCENT);
	uint cull_mask = allow_colored ? HWRT_MASK_ALL_SHADOW : HWRT_MASK_OPAQUE_SHADOW;
	uint samples = max(params.sample_count, 1u);

	vec3 accum = vec3(0.0);

	if (params.light_type == RT_LIGHT_DIRECTIONAL) {
		vec3 light_dir = normalize(params.light_pos_or_dir.xyz);
		float angular_radius = params.light_area_v.w;
		// Conservative backface early-out (skips ~35-45% of shadow rays on surfaces facing away from the light).
		if (dot(world_normal, light_dir) < -angular_radius - 0.25) {
			imageStore(output_shadow, pixel_pos, vec4(0.0));
			return;
		}
		if (angular_radius <= 1e-5) {
			samples = 1u;
		}
		vec3 t, b;
		build_onb(light_dir, t, b);

		for (uint s = 0u; s < samples; s++) {
			vec3 dir = light_dir;
			if (angular_radius > 1e-5) {
				vec2 disk = sample_disk_r2(pixel_pos, s, samples, params.frame_index) * angular_radius;
				dir = normalize(light_dir + t * disk.x + b * disk.y);
			}
			accum += trace_shadow_ray(ray_origin, dir, 0.001, 1e6, cull_mask, allow_colored);
		}
		accum /= float(samples);
	} else if (params.light_type == RT_LIGHT_OMNI || params.light_type == RT_LIGHT_SPOT) {
		vec3 to_light = params.light_pos_or_dir.xyz - world_pos;
		float dist = length(to_light);
		float range = params.light_area_u.w;
		if (dist <= 1e-4 || dist >= range) {
			imageStore(output_shadow, pixel_pos, vec4(1.0));
			return;
		}

		vec3 light_dir = to_light / dist;
		if (params.light_type == RT_LIGHT_SPOT) {
			float cos_angle = dot(-light_dir, normalize(params.light_dir_spot.xyz));
			if (cos_angle < params.light_dir_spot.w - 0.05) {
				imageStore(output_shadow, pixel_pos, vec4(1.0));
				return;
			}
		}

		float light_radius = params.light_area_v.w;
		// Conservative backface early-out accounting for finite light sphere radius.
		if (dot(world_normal, light_dir) < -(light_radius / max(dist, 0.1)) - 0.25) {
			imageStore(output_shadow, pixel_pos, vec4(0.0));
			return;
		}
		if (light_radius <= 1e-5) {
			samples = 1u;
		}
		vec3 t, b;
		build_onb(light_dir, t, b);

		for (uint s = 0u; s < samples; s++) {
			vec3 target = params.light_pos_or_dir.xyz;
			if (light_radius > 1e-5) {
				vec2 disk = sample_disk_r2(pixel_pos, s, samples, params.frame_index) * light_radius;
				target += t * disk.x + b * disk.y;
			}
			vec3 ray_vec = target - ray_origin;
			float ray_len = length(ray_vec);
			if (ray_len <= 0.002) {
				accum += vec3(1.0);
			} else {
				accum += trace_shadow_ray(ray_origin, ray_vec / ray_len, 0.001, max(ray_len - 0.001, 0.001), cull_mask, allow_colored);
			}
		}
		accum /= float(samples);
	} else {
		// RT_LIGHT_AREA
		vec3 to_center = params.light_pos_or_dir.xyz - world_pos;
		float dist = length(to_center);
		float range = params.light_area_u.w;
		vec3 area_u = params.light_area_u.xyz;
		vec3 area_v = params.light_area_v.xyz;
		float max_reach = range + length(area_u) + length(area_v);
		if (dist >= max_reach) {
			imageStore(output_shadow, pixel_pos, vec4(1.0));
			return;
		}
		if (dot(params.light_dir_spot.xyz, world_pos - params.light_pos_or_dir.xyz) <= 0.0) {
			imageStore(output_shadow, pixel_pos, vec4(1.0));
			return;
		}
		// Conservative backface early-out when all 4 area corners lie behind the shading plane.
		float max_corner_ndotl = dot(world_normal, to_center) + abs(dot(world_normal, area_u)) + abs(dot(world_normal, area_v));
		if (max_corner_ndotl < -0.25 * max(dist, 0.5)) {
			imageStore(output_shadow, pixel_pos, vec4(0.0));
			return;
		}

		for (uint s = 0u; s < samples; s++) {
			vec2 rnd = sample_unit_square_r2(pixel_pos, s, samples, params.frame_index) * 2.0 - 1.0;
			vec3 target = params.light_pos_or_dir.xyz + area_u * rnd.x + area_v * rnd.y;
			vec3 ray_vec = target - ray_origin;
			float ray_len = length(ray_vec);
			if (ray_len <= 0.002) {
				accum += vec3(1.0);
			} else {
				accum += trace_shadow_ray(ray_origin, ray_vec / ray_len, 0.001, max(ray_len - 0.001, 0.001), cull_mask, allow_colored);
			}
		}
		accum /= float(samples);
	}

	float lum = dot(accum, vec3(0.2126, 0.7152, 0.0722));
	imageStore(output_shadow, pixel_pos, vec4(accum, lum));
}
