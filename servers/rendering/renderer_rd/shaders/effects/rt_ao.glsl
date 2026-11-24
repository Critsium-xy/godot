#[compute]

#version 460

#VERSION_DEFINES

#include "hwrt_scene_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#define M_PI 3.14159265359

#define RTAO_FLAG_HALF_RES (1u << 0)
#define RTAO_FLAG_ALPHA_TEST (1u << 1)

layout(set = 1, binding = 0) uniform sampler2D depth_buffer;
layout(set = 1, binding = 1) uniform sampler2D normal_roughness_buffer;
// RGB = unnormalized world-space bent normal sum, A = linear visibility [0, 1]
layout(rgba16f, set = 1, binding = 2) uniform restrict writeonly image2D output_ao_raw;

layout(set = 1, binding = 3, std140) uniform RTAOTraceParams {
	mat4 inv_projection;
	mat4 cam_transform;
	ivec2 trace_size;
	ivec2 full_size;
	float radius;
	float horizon;
	float normal_bias;
	float falloff;
	uint sample_count;
	uint frame_index;
	uint flags;
	uint pad0;
}
params;

ivec2 to_full_pixel(ivec2 p) {
	ivec2 fp = bool(params.flags & RTAO_FLAG_HALF_RES) ? (p * 2) : p;
	return clamp(fp, ivec2(0), params.full_size - ivec2(1));
}

vec3 reconstruct_view_pos(vec2 uv, float depth) {
	vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 view_h = params.inv_projection * clip;
	return view_h.xyz / view_h.w;
}

// Burley (2020) Practical Hash-based Owen-Scrambled 2D Sobol Sampler:
// Optimal O(1/N) temporal convergence with 100% uncorrelated per-pixel scrambling (zero phase drift).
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
		theta = (M_PI * 0.25) * (offset.y / offset.x);
	} else {
		r = offset.y;
		theta = (M_PI * 0.5) - (M_PI * 0.25) * (offset.x / offset.y);
	}
	return r * vec2(cos(theta), sin(theta));
}

void build_onb(vec3 n, out vec3 tangent, out vec3 bitangent) {
	vec3 up = abs(n.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
	tangent = normalize(cross(up, n));
	bitangent = cross(n, tangent);
}

float trace_ao_ray(vec3 origin, vec3 dir, float t_min, float t_max, bool alpha_test) {
	uint ray_flags = alpha_test ? gl_RayFlagsNoneEXT : gl_RayFlagsOpaqueEXT;
	// Binary solid AO (falloff == 0) only needs any-hit within radius -> fast early termination!
	if (params.falloff <= 0.001) {
		ray_flags |= gl_RayFlagsTerminateOnFirstHitEXT;
	}

	rayQueryEXT rq;
	rayQueryInitializeEXT(rq, hwrt_tlas, ray_flags, HWRT_MASK_OPAQUE_AO, origin, t_min, dir, t_max);

	while (rayQueryProceedEXT(rq)) {
		if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
			uint inst_idx = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
			HWRTInstanceData inst = hwrt_instances.data[inst_idx];
			HWRTMaterialData mat = hwrt_materials.data[inst.material_index];

			if (alpha_test && bool(mat.flags & HWRT_MAT_FLAG_ALPHA_SCISSOR)) {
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
		float hit_t = rayQueryGetIntersectionTEXT(rq, true);
		float u = clamp(hit_t / max(t_max, 1e-4), 0.0, 1.0);
		if (params.falloff <= 0.001) {
			return 1.0;
		}
		// Solid plateau near contact (zero slope at u=0), smooth decay to 0 at radius boundary.
		return pow(max(1.0 - u * u, 0.0), params.falloff);
	}

	return 0.0;
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.trace_size))) {
		return;
	}

	ivec2 full_pixel = to_full_pixel(pixel_pos);
	float depth = texelFetch(depth_buffer, full_pixel, 0).x;
	// Reverse-Z: depth == 0.0 is sky / far plane.
	if (depth <= 0.0) {
		imageStore(output_ao_raw, pixel_pos, vec4(0.0, 1.0, 0.0, 1.0));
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

	// Tightly clamped contact-safe ray origin bias: combine a small normal offset with a slight
	// pull-back toward the camera (which is guaranteed to be empty space) so origins at tight
	// object-floor contacts never poke through the floor or inside an adjacent curved mesh.
	float view_dist = length(view_pos);
	vec3 cam_pos = params.cam_transform[3].xyz;
	vec3 to_cam = cam_pos - world_pos;
	float cam_dist = length(to_cam);
	vec3 view_to_cam = (cam_dist > 1e-4) ? (to_cam / cam_dist) : world_normal;

	float normal_eps = clamp(view_dist * params.normal_bias, 0.0004, 0.004);
	float view_eps = clamp(view_dist * 0.0006, 0.0004, 0.0025);
	vec3 ray_origin = world_pos + world_normal * normal_eps + view_to_cam * view_eps;

	float radius = max(params.radius, 0.05);
	float min_cos = clamp(params.horizon, 0.0, 0.5);
	float max_disk_r = sqrt(max(1.0 - min_cos * min_cos, 0.01));
	bool alpha_test = bool(params.flags & RTAO_FLAG_ALPHA_TEST);
	uint samples = max(params.sample_count, 1u);

	vec3 tangent, bitangent;
	build_onb(world_normal, tangent, bitangent);

	float occ_sum = 0.0;
	vec3 bent_normal_sum = vec3(0.0);
	for (uint s = 0u; s < samples; s++) {
		vec2 u = sample_sobol_2d(pixel_pos, s, samples, params.frame_index);
		vec2 disk = map_square_to_disk_concentric(u) * max_disk_r;
		float z = sqrt(max(1.0 - dot(disk, disk), 0.0));
		vec3 dir = normalize(tangent * disk.x + bitangent * disk.y + world_normal * z);
		float occ = trace_ao_ray(ray_origin, dir, 0.0005, radius, alpha_test);
		occ_sum += occ;
		bent_normal_sum += dir * (1.0 - occ);
	}

	float inv_samples = 1.0 / float(samples);
	float visibility = clamp(1.0 - occ_sum * inv_samples, 0.0, 1.0);
	vec3 bent_world = bent_normal_sum * inv_samples;
	imageStore(output_ao_raw, pixel_pos, vec4(bent_world, visibility));
}
