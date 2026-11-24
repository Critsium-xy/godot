#[compute]

#version 460

#VERSION_DEFINES

#include "hwrt_scene_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#define DLSS_RR_GUIDE_FLAG_ORTHOGONAL (1u << 0)
#define DLSS_RR_GUIDE_FLAG_HAS_RT_REFL_HIT_DIST (1u << 1)

layout(set = 1, binding = 0) uniform sampler2D color_buffer;
layout(set = 1, binding = 1) uniform sampler2D depth_buffer;
layout(set = 1, binding = 2) uniform sampler2D normal_roughness_buffer;
layout(set = 1, binding = 3) uniform sampler2D rt_refl_hit_dist_buffer;
layout(rgba16f, set = 1, binding = 4) uniform restrict writeonly image2D out_diffuse_albedo;
layout(rgba16f, set = 1, binding = 5) uniform restrict writeonly image2D out_specular_albedo;
layout(rgba8_snorm, set = 1, binding = 6) uniform restrict writeonly image2D out_normal_roughness;
layout(r16f, set = 1, binding = 7) uniform restrict writeonly image2D out_specular_hit_dist;

layout(set = 1, binding = 8, std140) uniform DLSSRRGuideParams {
	mat4 inv_projection;
	mat4 cam_transform;
	ivec2 screen_size;
	uint flags;
	uint pad0;
}
params;

vec3 safe_normalize(vec3 v, vec3 fallback) {
	float len_sq = dot(v, v);
	return (len_sq > 1e-12) ? (v * inversesqrt(len_sq)) : fallback;
}

vec3 reconstruct_view_pos(vec2 uv, float depth) {
	vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 v = params.inv_projection * clip;
	return v.xyz / v.w;
}

float decode_roughness(float raw_r) {
	float r = (raw_r > 0.5) ? (1.0 - raw_r) : raw_r;
	return clamp(r * (255.0 / 127.0), 0.0, 1.0);
}

// Brian Karis EnvBRDF approximation matching NVIDIA DLSS-RR reference integration.
vec3 dlssrr_env_brdf_approx(vec3 f0, float roughness, float n_dot_v) {
	const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
	const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
	vec4 r = roughness * c0 + c1;
	float a004 = min(r.x * r.x, exp2(-9.28 * n_dot_v)) * r.x + r.y;
	vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
	return f0 * ab.x + ab.y;
}

vec3 dlssrr_encode_diffuse_albedo(vec3 diffuse_albedo) {
	return clamp(diffuse_albedo, vec3(0.04), vec3(1.0));
}

bool trace_primary_material(vec3 ray_origin, vec3 ray_dir, float t_min, float t_max, out vec3 out_albedo, out float out_metallic) {
	rayQueryEXT rq;
	rayQueryInitializeEXT(rq, hwrt_tlas, gl_RayFlagsNoneEXT, 0xFFu, ray_origin, t_min, ray_dir, t_max);

	while (rayQueryProceedEXT(rq)) {
		if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
			uint inst_id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
			HWRTInstanceData inst = hwrt_instances.data[inst_id];
			HWRTMaterialData mat = hwrt_materials.data[inst.material_index];
			if (bool(mat.flags & HWRT_MAT_FLAG_TRANSPARENT)) {
				continue;
			}
			if (bool(mat.flags & HWRT_MAT_FLAG_ALPHA_SCISSOR)) {
				uint prim_id = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, false));
				vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
				vec4 ca = hwrt_evaluate_albedo_alpha(inst, mat, prim_id, bary);
				if (ca.a >= mat.alpha_scissor_threshold) {
					rayQueryConfirmIntersectionEXT(rq);
				}
			} else {
				rayQueryConfirmIntersectionEXT(rq);
			}
		}
	}

	if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionTriangleEXT) {
		uint inst_id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
		uint prim_id = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, true));
		vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, true);
		HWRTInstanceData inst = hwrt_instances.data[inst_id];
		HWRTMaterialData mat = hwrt_materials.data[inst.material_index];
		uvec3 tri = hwrt_fetch_triangle_indices(inst, prim_id);

		vec4 albedo_rgba;
		vec3 emission_unused;
		float roughness_unused;
		float metallic_val;
		hwrt_evaluate_surface_material(inst, mat, tri, bary, albedo_rgba, emission_unused, roughness_unused, metallic_val);
		out_albedo = clamp(albedo_rgba.rgb, vec3(0.0), vec3(1.0));
		out_metallic = clamp(metallic_val, 0.0, 1.0);
		return true;
	}

	return false;
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	vec2 uv = (vec2(pixel_pos) + 0.5) / vec2(params.screen_size);
	float depth = texelFetch(depth_buffer, pixel_pos, 0).x;

	if (depth <= 0.0) {
		// Sky pixel: tonemap HDR sky radiance into [0, 1) before writing to the RGBA16F diffuse
		// albedo guide; unclamped HDR sky/sun values (>1.0) break DLSS-RR demodulation.
		vec3 sky_color = max(texelFetch(color_buffer, pixel_pos, 0).rgb, vec3(0.0));
		vec3 sky_albedo = sky_color / (vec3(1.0) + sky_color);
		vec3 view_far = reconstruct_view_pos(uv, 1e-4);
		vec3 ray_dir;
		if (bool(params.flags & DLSS_RR_GUIDE_FLAG_ORTHOGONAL)) {
			ray_dir = safe_normalize(-params.cam_transform[2].xyz, vec3(0.0, 0.0, -1.0));
		} else {
			ray_dir = safe_normalize(mat3(params.cam_transform) * view_far, vec3(0.0, 0.0, -1.0));
		}
		imageStore(out_diffuse_albedo, pixel_pos, vec4(dlssrr_encode_diffuse_albedo(sky_albedo), 1.0));
		imageStore(out_specular_albedo, pixel_pos, vec4(0.0, 0.0, 0.0, 1.0));
		imageStore(out_normal_roughness, pixel_pos, vec4(-ray_dir, 0.0));
		imageStore(out_specular_hit_dist, pixel_pos, vec4(-1.0));
		return;
	}

	vec3 view_pos = reconstruct_view_pos(uv, depth);
	vec3 world_pos = (params.cam_transform * vec4(view_pos, 1.0)).xyz;

	vec4 nr = texelFetch(normal_roughness_buffer, pixel_pos, 0);
	vec3 view_normal = safe_normalize(nr.xyz * 2.0 - 1.0, vec3(0.0, 0.0, 1.0));
	vec3 world_normal = safe_normalize(mat3(params.cam_transform) * view_normal, vec3(0.0, 1.0, 0.0));
	float roughness = decode_roughness(nr.w);

	vec3 ray_origin;
	vec3 ray_dir;
	float cam_dist;
	if (bool(params.flags & DLSS_RR_GUIDE_FLAG_ORTHOGONAL)) {
		ray_dir = safe_normalize(-params.cam_transform[2].xyz, vec3(0.0, 0.0, -1.0));
		cam_dist = max(abs(view_pos.z), 0.1);
		ray_origin = world_pos - ray_dir * cam_dist;
	} else {
		ray_origin = params.cam_transform[3].xyz;
		vec3 to_surface = world_pos - ray_origin;
		cam_dist = max(length(to_surface), 1e-4);
		ray_dir = to_surface / cam_dist;
	}

	vec3 view_dir = -ray_dir;
	float n_dot_v = clamp(dot(world_normal, view_dir), 0.0, 1.0);

	// Tightly bracketed primary ray query around G-buffer depth to fetch surface albedo & metallic.
	vec3 base_albedo = vec3(0.5);
	float metallic = 0.0;
	float t_min = max(0.001, cam_dist * 0.98 - 0.02);
	float t_max = cam_dist * 1.02 + 0.02;
	bool hit_opaque = trace_primary_material(ray_origin, ray_dir, t_min, t_max, base_albedo, metallic);

	vec3 diffuse_albedo = dlssrr_encode_diffuse_albedo(base_albedo * (1.0 - metallic));
	vec3 f0 = mix(vec3(0.04), base_albedo, metallic);
	vec3 specular_albedo = clamp(dlssrr_env_brdf_approx(f0, roughness, n_dot_v), vec3(0.04), vec3(1.0));

	// Only report opaque RT reflection hit distance when the depth pixel matched an opaque HWRT
	// surface (prevents depth-writing transparents from inheriting unrelated background hit distances).
	float spec_hit_dist = -1.0;
	if (hit_opaque && roughness < 0.25 && bool(params.flags & DLSS_RR_GUIDE_FLAG_HAS_RT_REFL_HIT_DIST)) {
		float hd = textureLod(rt_refl_hit_dist_buffer, uv, 0.0).r;
		spec_hit_dist = (hd > 0.0) ? hd : -1.0;
	}

	imageStore(out_diffuse_albedo, pixel_pos, vec4(diffuse_albedo, 1.0));
	imageStore(out_specular_albedo, pixel_pos, vec4(specular_albedo, 1.0));
	imageStore(out_normal_roughness, pixel_pos, vec4(world_normal, roughness));
	imageStore(out_specular_hit_dist, pixel_pos, vec4(spec_hit_dist));
}
