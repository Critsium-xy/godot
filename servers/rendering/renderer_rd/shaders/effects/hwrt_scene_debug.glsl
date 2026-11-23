#[compute]

#version 460

#VERSION_DEFINES

#include "hwrt_scene_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba8, set = 1, binding = 0) uniform restrict writeonly image2D output_image;

layout(set = 1, binding = 1, std140) uniform HWRTDebugParams {
	mat4 inv_projection;
	mat4 cam_transform;
	ivec2 screen_size;
	uint mode; // 0 = Albedo + Wireframe, 1 = LOD / Instance Type Heatmap + Wireframe
	uint flags;
	float max_distance;
	float pad0;
	float pad1;
	float pad2;
}
params;

vec3 linear_to_srgb(vec3 c) {
	c = max(c, vec3(0.0));
	vec3 lo = c * 12.92;
	vec3 hi = 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055;
	return mix(lo, hi, step(vec3(0.0031308), c));
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.screen_size))) {
		return;
	}

	vec2 uv = (vec2(pixel_pos) + 0.5) / vec2(params.screen_size);
	vec2 ndc = uv * 2.0 - 1.0;

	// Reconstruct primary camera ray cleanly for both perspective (Reverse-Z) and orthographic projections.
	vec4 vp_near = params.inv_projection * vec4(ndc, 1.0, 1.0);
	vp_near /= vp_near.w;
	vec4 vp_mid = params.inv_projection * vec4(ndc, 0.5, 1.0);
	vp_mid /= vp_mid.w;

	vec3 ray_origin = (params.cam_transform * vec4(vp_near.xyz, 1.0)).xyz;
	vec3 ray_dir = normalize((params.cam_transform * vec4(vp_mid.xyz - vp_near.xyz, 0.0)).xyz);

	// Track up to 2 transparent surfaces in front of the closest opaque hit.
	float trans_t0 = 1e30;
	float trans_t1 = 1e30;
	vec4 trans_c0 = vec4(0.0);
	vec4 trans_c1 = vec4(0.0);

	rayQueryEXT rq;
	rayQueryInitializeEXT(
			rq,
			hwrt_tlas,
			gl_RayFlagsNoneEXT,
			HWRT_MASK_ALL_REFLECTION,
			ray_origin,
			0.001,
			ray_dir,
			params.max_distance);

	while (rayQueryProceedEXT(rq)) {
		if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
			uint inst_id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
			HWRTInstanceData inst = hwrt_instances.data[inst_id];
			HWRTMaterialData mat = hwrt_materials.data[inst.material_index];
			uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(rq, false);
			vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
			vec4 alb = hwrt_evaluate_albedo_alpha(inst, mat, prim_id, bary);

			if (bool(mat.flags & HWRT_MAT_FLAG_ALPHA_SCISSOR)) {
				if (alb.a >= mat.alpha_scissor_threshold) {
					rayQueryConfirmIntersectionEXT(rq);
				}
			} else if (bool(mat.flags & HWRT_MAT_FLAG_TRANSPARENT)) {
				float cand_t = rayQueryGetIntersectionTEXT(rq, false);
				float a_glass = clamp(alb.a, 0.0, 0.85);
				if (a_glass > 0.01) {
					vec3 glass_col = (params.mode == 1u) ? vec3(0.94, 0.24, 0.85) : (alb.rgb * 0.85 + mat.emission_roughness.rgb);
					if (cand_t < trans_t0) {
						trans_t1 = trans_t0;
						trans_c1 = trans_c0;
						trans_t0 = cand_t;
						trans_c0 = vec4(glass_col, a_glass);
					} else if (cand_t < trans_t1) {
						trans_t1 = cand_t;
						trans_c1 = vec4(glass_col, a_glass);
					}
				}
			} else {
				rayQueryConfirmIntersectionEXT(rq);
			}
		}
	}

	vec3 color;
	float hit_t = 1e30;

	if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
		hit_t = rayQueryGetIntersectionTEXT(rq, true);
		uint inst_id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
		uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(rq, true);
		vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, true);
		mat4x3 w2o = rayQueryGetIntersectionWorldToObjectEXT(rq, true);

		HWRTInstanceData inst = hwrt_instances.data[inst_id];
		HWRTMaterialData mat = hwrt_materials.data[inst.material_index];
		uvec3 tri = hwrt_fetch_triangle_indices(inst, prim_id);
		vec3 world_n = hwrt_fetch_triangle_world_normal(inst, tri, w2o, ray_dir);

		// Subtle headlight + hemisphere lighting so simplified geometry & normals read clearly.
		float ndotv = clamp(abs(dot(world_n, -ray_dir)), 0.0, 1.0);
		float hemi = world_n.y * 0.5 + 0.5;
		float shade = mix(0.28, 1.0, ndotv * 0.65 + hemi * 0.35);

		vec3 b3 = vec3(1.0 - bary.x - bary.y, bary.x, bary.y);
		float min_b = min(b3.x, min(b3.y, b3.z));
		float wire = 1.0 - smoothstep(0.0, 0.032, min_b);

		if (params.mode == 1u) {
			// LOD / Instance Type Heatmap:
			//   Magenta = Alpha-Scissor / Transparent
			//   Orange  = Dynamic Deformed BLAS (Skinned / BlendShape)
			//   Green   = Simplified Proxy LOD BLAS (lod_index > 0)
			//   Blue    = Full-Detail LOD 0 Static BLAS
			vec3 base_col;
			if (bool(mat.flags & (HWRT_MAT_FLAG_ALPHA_SCISSOR | HWRT_MAT_FLAG_TRANSPARENT))) {
				base_col = vec3(0.94, 0.24, 0.85);
			} else if (bool(inst.geometry_flags & HWRT_GEOM_FLAG_DYNAMIC_DEFORM)) {
				base_col = vec3(0.98, 0.55, 0.12);
			} else if (bool(inst.geometry_flags & HWRT_GEOM_FLAG_PROXY_LOD)) {
				base_col = vec3(0.18, 0.88, 0.32);
			} else {
				base_col = vec3(0.22, 0.56, 0.94);
			}
			color = base_col * shade;
			color = mix(color, vec3(0.03, 0.04, 0.05), wire * 0.72);
		} else {
			// Mode 0: Extracted RT Material Albedo + Emission + subtle triangle wireframe.
			vec4 alb;
			vec3 emis;
			float rough;
			float metal;
			hwrt_evaluate_surface_material(inst, mat, tri, bary, alb, emis, rough, metal);
			color = alb.rgb * shade + emis;
			color = color / (vec3(1.0) + color); // Simple Reinhard tonemap for HDR emission
			color = mix(color, color * 0.35 + vec3(0.02), wire * 0.45);
		}
	} else {
		// Background / culled space
		color = (params.mode == 1u) ? vec3(0.04, 0.05, 0.08) : mix(vec3(0.06, 0.08, 0.12), vec3(0.14, 0.22, 0.36), clamp(ray_dir.y * 0.5 + 0.5, 0.0, 1.0));
	}

	if (trans_t1 < hit_t && trans_c1.a > 0.01) {
		color = mix(color, trans_c1.rgb, trans_c1.a);
	}
	if (trans_t0 < hit_t && trans_c0.a > 0.01) {
		color = mix(color, trans_c0.rgb, trans_c0.a);
	}

	imageStore(output_image, pixel_pos, vec4(linear_to_srgb(color), 1.0));
}
