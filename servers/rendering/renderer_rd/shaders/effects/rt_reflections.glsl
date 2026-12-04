#[compute]

#version 460

#VERSION_DEFINES

#include "hwrt_scene_inc.glsl"
#include "rt_common_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

#ifndef RT_REFL_MAX_LIGHTS
#define RT_REFL_MAX_LIGHTS 16
#endif

#define RT_REFL_FLAG_ORTHOGONAL (1u << 0)
#define RT_REFL_FLAG_HIT_SHADOWS (1u << 1)
#define RT_REFL_FLAG_USE_REFL_CUBEMAP (1u << 2)
#define RT_REFL_FLAG_USE_REFL_COLOR (1u << 3)
#define RT_REFL_FLAG_USE_AMBIENT_LIGHT (1u << 4)
#define RT_REFL_FLAG_USE_AMBIENT_CUBEMAP (1u << 5)
#define RT_REFL_FLAG_HALF_RES (1u << 6)
#define RT_REFL_FLAG_CHECK_OCCLUDER (1u << 7)
#define RT_REFL_FLAG_OPAQUE_ONLY (1u << 8)
#define RT_REFL_FLAG_HYBRID_SSR (1u << 9)
#define RT_REFL_FLAG_RESOLVE_SSR (1u << 10)
#define RT_REFL_FLAG_PREMULTIPLY_OUTPUT (1u << 11)
#define RT_REFL_FLAG_USE_SHARC (1u << 12)

struct RTReflLight {
	vec4 pos_or_dir;   // xyz = world dir to light (dir) or world pos (pos), w = type (0=dir, 1=omni, 2=spot, 3=area)
	vec4 color_range;  // rgb = linear color * energy * exposure, a = inv_radius
	vec4 spot_dir_cos; // xyz = world forward dir, w = cos_spot_angle
	vec4 params;       // x = attenuation, y = inv_spot_attenuation, z = casts_shadow, w = shadow_opacity
};

// Set 1: Reflection pass inputs & outputs
layout(set = 1, binding = 0) uniform sampler2D depth_buffer;
layout(set = 1, binding = 1) uniform sampler2D normal_roughness_buffer;
#ifdef MODE_OCTMAP_ARRAY
layout(set = 1, binding = 2) uniform sampler2DArray radiance_octmap;
#else
layout(set = 1, binding = 2) uniform sampler2D radiance_octmap;
#endif
layout(rgba16f, set = 1, binding = 3) uniform restrict writeonly image2D output_reflection;
layout(r16f, set = 1, binding = 4) uniform restrict writeonly image2D output_hit_dist;
layout(set = 1, binding = 6) uniform sampler2D occluder_depth_buffer;
layout(set = 1, binding = 7) uniform sampler2D ssr_buffer;
layout(set = 1, binding = 8, std430) restrict readonly buffer SharcKeysBuffer {
	uint keys[];
}
sharc_keys;
layout(set = 1, binding = 9, std430) restrict readonly buffer SharcResolvedBuffer {
	vec4 resolved[];
}
sharc_resolved;

layout(set = 1, binding = 5, std140) uniform RTReflectionParams {
	mat4 inv_projection;
	mat4 cam_transform;
	mat4 sky_inv_orientation;
	vec4 ambient_color_energy;     // rgb = linear ambient * energy, a = bg_energy_multiplier
	vec4 reflection_color_sky_mix; // rgb = linear reflection color, a = ambient_color_sky_mix
	vec4 sky_params;               // x = border_size, y = max_roughness_lod, z = ibl_exposure_norm, w = emissive_exposure_norm
	ivec2 trace_size;
	ivec2 full_size;
	float max_roughness;
	float max_distance;
	float normal_bias;
	uint frame_index;
	uint flags;
	uint light_count;
	float sharc_cell_size;
	float rt_gi_energy;
	RTReflLight lights[RT_REFL_MAX_LIGHTS];
}
params;

float decode_roughness(float raw_w) {
	float r = raw_w;
	if (r > 0.5) {
		r = 1.0 - r;
	}
	return clamp(r / (127.0 / 255.0), 0.0, 1.0);
}

vec3 sample_radiance_octmap(vec3 world_dir, float roughness_val) {
	vec3 sky_dir = normalize((params.sky_inv_orientation * vec4(world_dir, 0.0)).xyz);
	vec2 oct_uv = rt_dir_to_oct_uv(sky_dir, params.sky_params.x);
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

vec3 evaluate_sky_reflection(vec3 world_dir, float roughness_val) {
	if (bool(params.flags & RT_REFL_FLAG_USE_REFL_CUBEMAP)) {
		vec3 rad = sample_radiance_octmap(world_dir, roughness_val);
		return rad * params.sky_params.z * params.ambient_color_energy.a;
	} else if (bool(params.flags & RT_REFL_FLAG_USE_REFL_COLOR)) {
		return params.reflection_color_sky_mix.rgb;
	}
	return vec3(0.0);
}

vec3 evaluate_ambient_irradiance(vec3 world_normal) {
	if (!bool(params.flags & RT_REFL_FLAG_USE_AMBIENT_LIGHT)) {
		return vec3(0.0);
	}
	vec3 amb = params.ambient_color_energy.rgb;
	if (bool(params.flags & RT_REFL_FLAG_USE_AMBIENT_CUBEMAP)) {
		vec3 sky_amb = sample_radiance_octmap(world_normal, 1.0) * params.sky_params.z * params.ambient_color_energy.a;
		amb = mix(amb, sky_amb, params.reflection_color_sky_mix.a);
	}
	return amb;
}

bool refl_sharc_query_level(vec3 world_pos, uint nface, uint level, float cell_size, out vec3 out_irrad) {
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

bool refl_sharc_query(vec3 world_pos, vec3 world_normal, out vec3 out_irrad) {
	uint level = sharc_compute_level(world_pos, params.cam_transform[3].xyz, params.sharc_cell_size);
	uint nface = sharc_quantize_normal(world_normal);
	if (refl_sharc_query_level(world_pos, nface, level, params.sharc_cell_size, out_irrad)) {
		return true;
	}
	if (level < SHARC_MAX_LEVEL && refl_sharc_query_level(world_pos, nface, level + 1u, params.sharc_cell_size, out_irrad)) {
		return true;
	}
	out_irrad = vec3(0.0);
	return false;
}

vec2 pixel_rand_2d(ivec2 px, uint frame) {
	// Blue-noise-like IGN spatial stratification + 32-bit integer fixed-point R2 temporal progression.
	// Prevents low-frequency boiling on rough glossy reflections without periodic wrap pops.
	uint n = frame + 1u;
	vec2 p = vec2(px);
	vec2 spatial = vec2(ign(p), ign(vec2(p.y, -p.x) + vec2(17.0, 31.0)));
	vec2 temporal = vec2(
			float((n * 3242174889u) >> 8u), // floor(2^32 * 0.7548776662466927)
			float((n * 2447445413u) >> 8u)  // floor(2^32 * 0.5698402909980532)
	) * (1.0 / 16777216.0);
	return fract(spatial + temporal);
}

void make_tangent_frame(vec3 n, out vec3 t, out vec3 b) {
	vec3 ref_axis = (abs(n.y) < 0.999) ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
	t = normalize(cross(ref_axis, n));
	b = cross(n, t);
}

vec3 sample_ggx_reflection_dir(vec3 view_dir, vec3 normal_dir, float roughness, vec2 xi) {
	float alpha = max(roughness * roughness, 0.0016);
	float alpha2 = alpha * alpha;
	// Gently trim extreme grazing tail of the GGX distribution to reduce firefly variance.
	float u1 = xi.x * 0.90;
	float phi = 2.0 * RT_PI * xi.y;
	float cos_theta = sqrt(clamp((1.0 - u1) / max(1.0 + (alpha2 - 1.0) * u1, 1e-6), 0.0, 1.0));
	float sin_theta = sqrt(max(1.0 - cos_theta * cos_theta, 0.0));

	vec3 t;
	vec3 b;
	make_tangent_frame(normal_dir, t, b);
	vec3 half_vec = normalize(t * (sin_theta * cos(phi)) + b * (sin_theta * sin(phi)) + normal_dir * cos_theta);
	vec3 refl = reflect(-view_dir, half_vec);

	// Keep sampled ray strictly in the upper hemisphere of the shading normal.
	if (dot(refl, normal_dir) <= 0.005) {
		refl = reflect(-view_dir, normal_dir);
	}
	return normalize(refl);
}

float trace_secondary_shadow(vec3 origin, vec3 dir, float max_t) {
	rayQueryEXT shadow_rq;
	rayQueryInitializeEXT(
			shadow_rq,
			hwrt_tlas,
			gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT,
			HWRT_MASK_OPAQUE_SHADOW,
			origin,
			0.002,
			dir,
			max_t);
	while (rayQueryProceedEXT(shadow_rq)) {
	}
	return (rayQueryGetIntersectionTypeEXT(shadow_rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) ? 1.0 : 0.0;
}

// Karis / Lazarov analytical EnvBRDF approximation (~6 ALU, 0 texture fetches) matching Forward+ prefiltered_dfg.
vec2 env_brdf_approx(float roughness, float ndotv) {
	const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
	const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
	vec4 r = roughness * c0 + c1;
	float a004 = min(r.x * r.x, exp2(-9.28 * ndotv)) * r.x + r.y;
	return vec2(-1.04, 1.04) * a004 + r.zw;
}

vec3 shade_reflected_hit(
		vec3 hit_pos,
		vec3 hit_normal,
		vec3 view_dir,
		vec3 albedo,
		vec3 emission,
		float roughness,
		float metallic) {
	vec3 diffuse_color = albedo * (1.0 - metallic);
	vec3 f0 = mix(vec3(0.04), albedo, metallic);

	// 1. Emission + Indirect GI (SHaRC world-space irradiance cache when RTGI is active) + Occlusion-Aware Specular IBL
	vec3 total = emission * params.sky_params.w;

	vec3 bounce_dir = reflect(-view_dir, hit_normal);
	float ndotv = clamp(dot(hit_normal, view_dir), 0.001, 1.0);
	float horizon = clamp(1.0 + dot(bounce_dir, hit_normal), 0.0, 1.0);
	vec2 ab = env_brdf_approx(roughness, ndotv);
	float f90 = clamp(50.0 * f0.g, metallic, 1.0);
	vec3 spec_ibl_weight = max(f0 * ab.x + f90 * ab.y, vec3(0.0));

	if (bool(params.flags & RT_REFL_FLAG_USE_SHARC)) {
		vec3 indirect_diff;
		if (refl_sharc_query(hit_pos, hit_normal, indirect_diff)) {
			vec3 gi_irrad = indirect_diff * params.rt_gi_energy;
			total += diffuse_color * gi_irrad;
			// Use local SHaRC irradiance instead of unoccluded outdoor sky for secondary specular IBL
			// so dark indoor surfaces never leak bright outdoor sky into reflections.
			total += spec_ibl_weight * (horizon * horizon) * gi_irrad;
		} else {
			// SHaRC cache miss: gate fallback sky ambient & specular IBL with a visibility ray to prevent indoor sky leak.
			float hit_bias = max(params.normal_bias * 2.0, 0.015);
			float sky_vis = trace_secondary_shadow(hit_pos + hit_normal * hit_bias, hit_normal, params.max_distance);
			if (sky_vis > 0.001) {
				total += diffuse_color * evaluate_ambient_irradiance(hit_normal) * sky_vis;
				total += spec_ibl_weight * (horizon * horizon) * evaluate_sky_reflection(bounce_dir, max(roughness, 0.12)) * sky_vis;
			}
		}
	} else {
		total += diffuse_color * evaluate_ambient_irradiance(hit_normal);
		total += spec_ibl_weight * (horizon * horizon) * evaluate_sky_reflection(bounce_dir, max(roughness, 0.12));
	}

	// 2. Direct Lighting from Active Scene Lights
	bool do_hit_shadows = bool(params.flags & RT_REFL_FLAG_HIT_SHADOWS);
	float spec_rough = max(roughness, 0.12); // Secondary bounce roughness regularization
	float a = spec_rough * spec_rough;
	float a2 = a * a;
	float k_vis = (spec_rough + 1.0);
	k_vis = (k_vis * k_vis) * 0.125;

	for (uint i = 0u; i < params.light_count; i++) {
		RTReflLight l = params.lights[i];
		uint ltype = uint(l.pos_or_dir.w + 0.5);

		vec3 light_dir;
		float atten = 1.0;
		float shadow_dist = params.max_distance;

		if (ltype == 0u) {
			// Directional light
			light_dir = normalize(l.pos_or_dir.xyz);
		} else {
			// Omni, Spot, or Area (approximated from center with radial falloff)
			vec3 to_light = l.pos_or_dir.xyz - hit_pos;
			float dist = length(to_light);
			if (dist <= 1e-4 || dist * l.color_range.a >= 1.0) {
				continue;
			}
			light_dir = to_light / dist;
			atten = compute_radial_attenuation(dist, l.color_range.a, l.params.x);
			shadow_dist = max(dist - 0.02, 0.005);

			if (ltype == 2u) {
				atten *= compute_spot_attenuation(light_dir, l.spot_dir_cos.xyz, l.spot_dir_cos.w, l.params.y);
			} else if (ltype == 3u) {
				float front = max(dot(-light_dir, normalize(l.spot_dir_cos.xyz)), 0.0);
				atten *= front;
			}
		}

		float ndotl = dot(hit_normal, light_dir);
		if (ndotl <= 0.0 || atten <= 1e-5) {
			continue;
		}

		float shadow = 1.0;
		if (do_hit_shadows && l.params.z > 0.5 && l.params.w > 0.001) {
			float hit_bias = max(params.normal_bias * 2.0, 0.015);
			float vis = trace_secondary_shadow(hit_pos + hit_normal * hit_bias, light_dir, shadow_dist);
			shadow = mix(1.0, vis, l.params.w);
		}

		if (shadow <= 1e-4) {
			continue;
		}

		// Diffuse Lambert (Godot LightStorage energy already includes PI scaling)
		vec3 brdf = diffuse_color * (1.0 / RT_PI);

		// Compact GGX specular term
		vec3 h_raw = view_dir + light_dir;
		float h_len_sq = dot(h_raw, h_raw);
		vec3 h = (h_len_sq > 1e-12) ? (h_raw * inversesqrt(h_len_sq)) : hit_normal;
		float ndoth = max(dot(hit_normal, h), 0.0);
		float vdoth = max(dot(view_dir, h), 0.0);
		float denom = ndoth * ndoth * (a2 - 1.0) + 1.0;
		float D = a2 / max(RT_PI * denom * denom, 1e-5);
		float g_v = ndotv / (ndotv * (1.0 - k_vis) + k_vis);
		float g_l = ndotl / (ndotl * (1.0 - k_vis) + k_vis);
		vec3 F = f0 + (1.0 - f0) * pow(1.0 - vdoth, 5.0);
		vec3 spec = (D * g_v * g_l) * F / max(4.0 * ndotv * ndotl, 1e-4);
		brdf += min(spec, vec3(8.0));

		total += brdf * l.color_range.rgb * (ndotl * atten * shadow);
	}

	if (any(isnan(total)) || any(isinf(total))) {
		return vec3(0.0);
	}
	// Clamp extreme HDR spikes for numerical stability in downstream denoising.
	return min(max(total, vec3(0.0)), vec3(64.0));
}

void main() {
	ivec2 pixel_pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pixel_pos, params.trace_size))) {
		return;
	}

	ivec2 full_pixel = bool(params.flags & RT_REFL_FLAG_HALF_RES) ? (pixel_pos * 2) : pixel_pos;
	full_pixel = clamp(full_pixel, ivec2(0), params.full_size - ivec2(1));

	float depth = texelFetch(depth_buffer, full_pixel, 0).x;
	if (depth <= 0.0) {
		imageStore(output_reflection, pixel_pos, vec4(0.0));
		imageStore(output_hit_dist, pixel_pos, vec4(0.0));
		return;
	}

	// Skip pixels occluded by closer opaque scene geometry (Reverse-Z: larger depth is closer).
	if (bool(params.flags & RT_REFL_FLAG_CHECK_OCCLUDER)) {
		float occ_depth = texelFetch(occluder_depth_buffer, full_pixel, 0).x;
		if (depth < occ_depth - 1e-4) {
			imageStore(output_reflection, pixel_pos, vec4(0.0));
			imageStore(output_hit_dist, pixel_pos, vec4(0.0));
			return;
		}
	}

	vec4 nr_raw = texelFetch(normal_roughness_buffer, full_pixel, 0);
	float roughness = decode_roughness(nr_raw.w);
	float fade_start = max(params.max_roughness - 0.12, 0.0);
	float coverage = 1.0 - smoothstep(fade_start, params.max_roughness, roughness);

	if (coverage <= 0.001) {
		imageStore(output_reflection, pixel_pos, vec4(0.0));
		imageStore(output_hit_dist, pixel_pos, vec4(0.0));
		return;
	}

	vec2 uv = (vec2(full_pixel) + 0.5) / vec2(params.full_size);

	// Hybrid SSR + RT: skip RT ray trace when SSR already has a solid on-screen hit, and smoothly blend
	// partial-confidence SSR transitions with RT hits to avoid hard blocky seams on rough/normal-mapped floors.
	vec3 ssr_rad_blend = vec3(0.0);
	float ssr_blend_weight = 0.0;
	if (bool(params.flags & RT_REFL_FLAG_HYBRID_SSR)) {
		vec4 ssr_val = textureLod(ssr_buffer, uv, 0.0);
		if (bool(params.flags & RT_REFL_FLAG_RESOLVE_SSR)) {
			const vec3 rec709_luma = vec3(0.2126, 0.7152, 0.0722);
			ssr_val.rgb /= max(1.0 - dot(ssr_val.rgb, rec709_luma), 1e-4);
		}
		float ssr_rough_fade = smoothstep(0.0, 1.0, 1.0 - clamp((roughness - 0.6) / (0.7 - 0.6), 0.0, 1.0));
		ssr_val *= ssr_rough_fade;
		if (ssr_val.a >= 0.98) {
			vec3 ssr_rad = min(max(ssr_val.rgb / max(ssr_val.a, 1e-4), vec3(0.0)), vec3(64.0));
			float out_scale = bool(params.flags & RT_REFL_FLAG_PREMULTIPLY_OUTPUT) ? coverage : 1.0;
			imageStore(output_reflection, pixel_pos, vec4(ssr_rad * out_scale, coverage));
			// SSR does not output a reflection hit distance; write -1.0 (unknown) rather than
			// a fabricated 0.5m distance that corrupts virtual reflection reprojection and DLSS-RR.
			imageStore(output_hit_dist, pixel_pos, vec4(-1.0));
			return;
		} else if (ssr_val.a > 0.05) {
			ssr_rad_blend = min(max(ssr_val.rgb / max(ssr_val.a, 1e-4), vec3(0.0)), vec3(64.0));
			ssr_blend_weight = smoothstep(0.05, 0.98, ssr_val.a);
		}
	}

	vec4 clip_pos = vec4(uv * 2.0 - 1.0, depth, 1.0);
	vec4 view_pos_h = params.inv_projection * clip_pos;
	vec3 view_pos = view_pos_h.xyz / view_pos_h.w;
	vec3 world_pos = (params.cam_transform * vec4(view_pos, 1.0)).xyz;

	vec3 raw_vn = nr_raw.xyz * 2.0 - 1.0;
	float vn_len2 = dot(raw_vn, raw_vn);
	vec3 view_normal = (vn_len2 > 1e-8) ? (raw_vn * inversesqrt(vn_len2)) : vec3(0.0, 0.0, 1.0);
	vec3 world_normal = normalize(mat3(params.cam_transform) * view_normal);

	vec3 view_dir;
	if (bool(params.flags & RT_REFL_FLAG_ORTHOGONAL)) {
		view_dir = normalize(params.cam_transform[2].xyz);
	} else {
		view_dir = normalize(params.cam_transform[3].xyz - world_pos);
	}

	// Ensure shading normal faces the viewer to prevent self-intersection on grazing normal-mapped edges.
	if (dot(world_normal, view_dir) < 0.001) {
		world_normal = normalize(world_normal + view_dir * (0.05 - dot(world_normal, view_dir)));
	}

	vec3 ray_dir;
	if (roughness < 0.02) {
		ray_dir = normalize(reflect(-view_dir, world_normal));
	} else {
		vec2 xi = pixel_rand_2d(pixel_pos, params.frame_index);
		ray_dir = sample_ggx_reflection_dir(view_dir, world_normal, roughness, xi);
	}

	float dist_bias = max(abs(view_pos.z) * 0.0012, params.normal_bias);
	vec3 ray_origin = world_pos + world_normal * dist_bias;

	// Track up to 2 foreground transparent glass surfaces encountered along the reflection ray.
	float trans_t0 = 1e30;
	float trans_t1 = 1e30;
	vec4 trans_c0 = vec4(0.0);
	vec4 trans_c1 = vec4(0.0);

	uint ray_mask = bool(params.flags & RT_REFL_FLAG_OPAQUE_ONLY) ? HWRT_MASK_OPAQUE_REFLECTION : HWRT_MASK_ALL_REFLECTION;

	rayQueryEXT rq;
	rayQueryInitializeEXT(
			rq,
			hwrt_tlas,
			gl_RayFlagsNoneEXT,
			ray_mask,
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
				float a_glass = clamp(alb.a, 0.0, 0.95);
				vec3 glass_lit = alb.rgb * (evaluate_ambient_irradiance(vec3(0.0, 1.0, 0.0)) + vec3(0.25)) + mat.emission_roughness.rgb * params.sky_params.w;
				if (a_glass > 0.01) {
					if (cand_t < trans_t0) {
						trans_t1 = trans_t0;
						trans_c1 = trans_c0;
						trans_t0 = cand_t;
						trans_c0 = vec4(glass_lit, a_glass);
					} else if (cand_t < trans_t1) {
						trans_t1 = cand_t;
						trans_c1 = vec4(glass_lit, a_glass);
					}
				}
			} else {
				rayQueryConfirmIntersectionEXT(rq);
			}
		}
	}

	vec3 radiance;
	float hit_dist;

	if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
		hit_dist = rayQueryGetIntersectionTEXT(rq, true);
		uint inst_id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
		uint prim_id = rayQueryGetIntersectionPrimitiveIndexEXT(rq, true);
		vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, true);
		mat4x3 w2o = rayQueryGetIntersectionWorldToObjectEXT(rq, true);

		HWRTInstanceData inst = hwrt_instances.data[inst_id];
		HWRTMaterialData mat = hwrt_materials.data[inst.material_index];
		uvec3 tri = hwrt_fetch_triangle_indices(inst, prim_id);

		vec3 hit_pos = ray_origin + ray_dir * hit_dist;
		vec3 hit_normal = hwrt_fetch_triangle_world_normal(inst, tri, w2o, ray_dir);

		vec4 hit_albedo;
		vec3 hit_emission;
		float hit_roughness;
		float hit_metallic;
		hwrt_evaluate_surface_material(inst, mat, tri, bary, hit_albedo, hit_emission, hit_roughness, hit_metallic);

		if (bool(mat.flags & HWRT_MAT_FLAG_UNSHADED)) {
			radiance = min(max(hit_albedo.rgb, vec3(0.0)), vec3(64.0));
		} else {
			radiance = shade_reflected_hit(
					hit_pos,
					hit_normal,
					-ray_dir,
					hit_albedo.rgb,
					hit_emission,
					hit_roughness,
					hit_metallic);
		}
	} else {
		hit_dist = -1.0;
		radiance = evaluate_sky_reflection(ray_dir, roughness);
	}

	// Composite foreground transparent layers (back-to-front: farther layer t1 first, then nearer t0).
	float opaque_limit = (hit_dist > 0.0) ? hit_dist : params.max_distance;
	if (trans_t1 < opaque_limit && trans_c1.a > 0.01) {
		radiance = mix(radiance, trans_c1.rgb, trans_c1.a);
	}
	if (trans_t0 < opaque_limit && trans_c0.a > 0.01) {
		radiance = mix(radiance, trans_c0.rgb, trans_c0.a);
		hit_dist = (hit_dist > 0.0) ? min(hit_dist, trans_t0) : trans_t0;
	}

	if (ssr_blend_weight > 0.001) {
		radiance = mix(radiance, ssr_rad_blend, ssr_blend_weight);
	}

	float out_scale = bool(params.flags & RT_REFL_FLAG_PREMULTIPLY_OUTPUT) ? coverage : 1.0;
	imageStore(output_reflection, pixel_pos, vec4(radiance * out_scale, coverage));
	imageStore(output_hit_dist, pixel_pos, vec4(hit_dist, 0.0, 0.0, 0.0));
}
