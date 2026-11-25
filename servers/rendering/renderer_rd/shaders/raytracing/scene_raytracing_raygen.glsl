#[raygen]

#version 460

#extension GL_EXT_control_flow_attributes : enable

#VERSION_DEFINES

// clang-format off
#include "raytracing_inc.glsl"
#include "../scene_data_inc.glsl"
// clang-format on

#pragma shader_stage(raygen)
#extension GL_EXT_ray_tracing : enable
#extension GL_EXT_nonuniform_qualifier : enable
#ifdef USE_SER
#extension GL_EXT_shader_invocation_reorder : enable
#endif

#define GLSL 1
#define RT_STAGE_RAYGEN 1
#include "raytracing_common_inc.glsl"

layout(set = 0, binding = 0, rgba16f) uniform image2D image;
layout(set = 0, binding = 1) uniform accelerationStructureEXT tlas;
layout(set = 1, binding = 0) uniform texture2D bindless_textures[];
#include "raytracing_samplers_inc.glsl"

layout(location = 0) rayPayloadEXT PathPayload payload;

void main() {
	uvec2 pixel = gl_LaunchIDEXT.xy;
	const vec2 pixel_center = vec2(pixel) + vec2(0.5);
	const vec2 in_uv = pixel_center / vec2(gl_LaunchSizeEXT.xy);
	vec2 d = in_uv * 2.0 - 1.0;

	mat4 inv_view = transpose(mat4(scene_data_block.data.inv_view_matrix[0],
			scene_data_block.data.inv_view_matrix[1],
			scene_data_block.data.inv_view_matrix[2],
			vec4(0.0, 0.0, 0.0, 1.0)));

	// Unproject near (reverse-Z = 1.0) and far (reverse-Z = 0.0) points so both
	// perspective and orthographic cameras work accurately and primary rays respect z_near / z_far.
	vec4 near_v = scene_data_block.data.inv_projection_matrix * vec4(d.x, d.y, 1.0, 1.0);
	vec4 far_v = scene_data_block.data.inv_projection_matrix * vec4(d.x, d.y, 0.0, 1.0);
	vec3 near_view = near_v.xyz / near_v.w;
	vec3 primary_origin = (inv_view * vec4(near_view, 1.0)).xyz;
	vec3 primary_dir;
	float primary_t_max;
	if (abs(far_v.w) > 1e-6) {
		vec3 far_view = far_v.xyz / far_v.w;
		vec3 far_world = (inv_view * vec4(far_view, 1.0)).xyz;
		vec3 ray_delta = far_world - primary_origin;
		primary_t_max = length(ray_delta);
		primary_dir = ray_delta / max(primary_t_max, 1e-6);
	} else {
		// Infinite far plane fallback.
		primary_dir = normalize((inv_view * vec4(far_v.xyz, 0.0)).xyz);
		primary_t_max = 10000.0;
	}

	// Sample count from specialization constant, frame index from uniform
	const uint samples_per_pixel = RT_GET_SAMPLE_COUNT();
	uint frame_index = uint(get_rt_param(RT_PARAM_FRAME_INDEX));

	// Accumulate multiple samples per pixel
	vec3 total_radiance = vec3(0.0);

	const uint max_bounces = RT_GET_MAX_BOUNCES();
	const uint light_count = uint(get_rt_param(RT_PARAM_LIGHT_COUNT));
	const uint area_light_count = uint(get_rt_param(RT_PARAM_AREA_LIGHT_COUNT));

	// TODO: when we have a spp > 0 the first raycast is always identical,
	// we should move it out of the loop

	[[dont_unroll]] for (uint sample_idx = 0u; sample_idx < samples_per_pixel; sample_idx++) {
		PathState ps;
		ps.radiance = vec3(0.0);
		ps.throughput = vec3(1.0);
		ps.packed_bounces_flags = (sample_idx == 0u) ? set_sample_zero(0u) : 0u;
		ps.rng_state = init_rng(pixel, frame_index, sample_idx);
		ps.hit_t = 0.0;
		ps.offset_normal = vec3(0.0, 0.0, 1.0);
		ps.next_ray_dir = vec3(0.0, 0.0, 1.0);
		ps.brdf_pdf = 0.0;
		ps.light_select_pdf = 0.0;

		vec3 ray_origin = primary_origin;
		vec3 ray_dir = primary_dir;

		[[dont_unroll]] for (uint bounce = 0u; bounce <= max_bounces; bounce++) {
			vec3 pre_bounce_throughput = ps.throughput;
			float prev_brdf_pdf = ps.brdf_pdf;
			float prev_light_select_pdf = ps.light_select_pdf;
			bool prev_is_spec = is_specular_bounce(ps.packed_bounces_flags);
			bool prev_is_delta = is_delta_bounce(ps.packed_bounces_flags);
			bool prev_was_indirect = get_diffuse_bounces(ps.packed_bounces_flags) > (prev_is_spec ? 0u : 1u);

			path_pack(payload, ps);

			float ray_t_min = (bounce == 0u) ? 0.0 : 0.001;
			float ray_t_max = (bounce == 0u) ? primary_t_max : 10000.0;

#ifdef USE_SER
			hitObjectEXT hitObject;
			hitObjectTraceRayEXT(hitObject, tlas, RT_RAY_FLAGS, 0x01, 0, 0, 0, ray_origin, ray_t_min, ray_dir, ray_t_max, 0);

			// Reorder with a coherence hint that has 8 bits
			uint hint = 0;
			if (hitObjectIsHitEXT(hitObject)) {
				// TODO: This hint barely does anything. There is a lot of untapped potential here.
				hint = hitObjectGetInstanceIdEXT(hitObject);
			}
			reorderThreadEXT(hitObject, hint, 8);

			hitObjectExecuteShaderEXT(hitObject, 0);
#else
			traceRayEXT(tlas, RT_RAY_FLAGS, 0x01, 0, 0, 0, ray_origin, ray_t_min, ray_dir, ray_t_max, 0);
#endif

			ps = path_unpack(payload);

			// Analytic ray-rectangle intersection for bounce rays against Area Lights with
			// Balance Heuristic MIS (makes smooth/mirror surfaces reflect sharp rectangular
			// softboxes cleanly without double-counting NEE).
			if (bounce >= 1u && area_light_count > 0u) {
				float t_geom = max(ps.hit_t, 0.0);
				for (uint li = 0u; li < light_count; li++) {
					RTLightData al = rt_lights[li];
					if (al.type != RT_LIGHT_TYPE_AREA) {
						continue;
					}
					float t_rect;
					vec2 hit_uv;
					if (!area_light_intersect(ray_origin, ray_dir, t_geom, al, t_rect, hit_uv)) {
						continue;
					}
					float closest_dist_sq = area_light_closest_dist_sq(ray_origin, al);
					if (al.max_range_squared > 0.0 && closest_dist_sq > al.max_range_squared) {
						continue;
					}
					float solid_angle = area_light_solid_angle(ray_origin, al);
					if (solid_angle <= 1e-6) {
						continue;
					}
					float p_light = prev_light_select_pdf / solid_angle;
					float w_brdf = prev_is_delta
							? 1.0
							: (prev_brdf_pdf / max(prev_brdf_pdf + p_light, 1e-10));
					vec3 light_emission = al.emission;
					if (al.area_texture_idx != 0xFFFFFFFFu) {
						light_emission *= textureLod(sampler2D(bindless_textures[nonuniformEXT(al.area_texture_idx)], SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP), hit_uv, 0.0).rgb;
					}
					float atten = area_light_attenuation_ltc(sqrt(closest_dist_sq), al.inv_max_range, al.attenuation);
					float indirect_mul = prev_was_indirect ? al.indirect_energy : 1.0;
					float spec_mul = prev_is_spec ? max(al.specular_amount, 0.0) : 1.0;
					ps.radiance += pre_bounce_throughput * light_emission * (atten * indirect_mul * spec_mul * w_brdf);
				}
			}

			if (is_path_terminated(ps.packed_bounces_flags)) {
				break;
			}
			// Reconstruct the next ray origin from the current ray + hit distance, apply bias
			vec3 hit_pos = ray_origin + ray_dir * ps.hit_t;
			ray_origin = offset_ray_origin(hit_pos, ps.offset_normal);
			ray_dir = ps.next_ray_dir;
		}

		if (!any(isnan(ps.radiance)) && !any(isinf(ps.radiance))) {
			total_radiance += max(ps.radiance, vec3(0.0));
		}
	}

	vec3 final_radiance = total_radiance / float(samples_per_pixel);

	imageStore(image, ivec2(pixel), vec4(final_radiance, 1.0));
}

#[miss]

#version 460

#VERSION_DEFINES

#pragma shader_stage(miss)
#extension GL_EXT_ray_tracing : enable

#define GLSL 1
#define RT_STAGE_MISS 1

// clang-format off
#include "raytracing_inc.glsl"
#include "../scene_data_inc.glsl"
#include "brdf_inc.glsl"
#include "raytracing_common_inc.glsl"
// clang-format on

layout(location = 0) rayPayloadInEXT PathPayload payload;

#ifdef USE_RADIANCE_OCTMAP_ARRAY

layout(set = 0, binding = 7) uniform texture2DArray radiance_octmap;
layout(set = 0, binding = 8) uniform sampler radiance_sampler;

// Array-backed octahedral radiance: roughness selects the prefiltered array
// layer (with a blend between adjacent layers). Ray/hit stages have no
// screen-space derivatives, so the intra-layer mip is fixed at 0.0; roughness is
// represented entirely by the layer selection.
vec3 radiance_octmap_sample(vec2 p_oct_uv, float p_roughness) {
	float layer;
	float blend = modf(clamp(p_roughness, 0.0, 1.0) * MAX_ROUGHNESS_LOD, layer);
	vec3 a = textureLod(sampler2DArray(radiance_octmap, radiance_sampler), vec3(p_oct_uv, layer), 0.0).rgb;
	if (blend <= 0.001 || layer >= MAX_ROUGHNESS_LOD) {
		return a;
	}
	vec3 b = textureLod(sampler2DArray(radiance_octmap, radiance_sampler), vec3(p_oct_uv, min(layer + 1.0, MAX_ROUGHNESS_LOD)), 0.0).rgb;
	return mix(a, b, blend);
}

#else

layout(set = 0, binding = 7) uniform texture2D radiance_octmap;
layout(set = 0, binding = 8) uniform sampler radiance_sampler;

// Single-texture octahedral radiance: roughness maps to the mip LOD.
vec3 radiance_octmap_sample(vec2 p_oct_uv, float p_roughness) {
	return textureLod(sampler2D(radiance_octmap, radiance_sampler), p_oct_uv, clamp(p_roughness, 0.0, 1.0) * MAX_ROUGHNESS_LOD).rgb;
}

#endif // USE_RADIANCE_OCTMAP_ARRAY

void main() {
	PathState ps = path_unpack(payload);

#if !defined(USE_SER)
	// Shadow rays that miss mean the light is visible (no occluder).
	if (is_shadow_ray(ps.packed_bounces_flags)) {
		ps.radiance = vec3(1.0);
		path_pack(payload, ps);
		return;
	}
#endif

	// Miss always ends the path; mark hit_t = 10000.0 so raygen knows no geometry occluded area lights.
	ps.packed_bounces_flags = set_path_terminated(ps.packed_bounces_flags);
	ps.hit_t = 10000.0;

#ifdef RT_DEBUG_ENABLED
	{
		int VIS_MODE = int(get_rt_param(RT_PARAM_VIS_MODE));
		// Specular hit distance: the first-bounce closest_hit pre-seeds the
		// "no hit" color into radiance, so a missed reflection just keeps it.
		if (VIS_MODE == 13 && get_total_bounces(ps.packed_bounces_flags) > 0u) {
			path_pack(payload, ps);
			return;
		}
	}
#endif // RT_DEBUG_ENABLED

	// Primary ray miss: write depth, velocity, and DLSS RR defaults (sample 0 only).
	{
		uint total_bounces = get_total_bounces(ps.packed_bounces_flags);
		if (total_bounces == 0u && is_sample_zero(ps.packed_bounces_flags)) {
			ivec2 pixel = ivec2(gl_LaunchIDEXT.xy);

			imageStore(rt_depth_image, pixel, vec4(0.0));

			// Sky velocity: project pure infinite direction (w=0) so camera translation introduces
			// zero parallax error; falls back to zero motion on orthographic projections (clip.w=0).
			{
				vec4 curr_sky_clip = curr_vp_unjittered * vec4(gl_WorldRayDirectionEXT, 0.0);
				vec4 prev_sky_clip = prev_vp_unjittered * vec4(gl_WorldRayDirectionEXT, 0.0);
				vec2 sky_mv = vec2(0.0);
				if (abs(curr_sky_clip.w) > 1e-6 && abs(prev_sky_clip.w) > 1e-6) {
					vec2 curr_uv = (curr_sky_clip.xy / curr_sky_clip.w) * 0.5 + 0.5;
					vec2 prev_uv = (prev_sky_clip.xy / prev_sky_clip.w) * 0.5 + 0.5;
					sky_mv = prev_uv - curr_uv;
				}
				imageStore(rt_velocity_image, pixel, vec4(sky_mv, 0.0, 0.0));
			}
		}
	}

	mat3 camera_basis = mat3(scene_data_block.data.inv_view_matrix);
	mat3 world_to_sky = scene_data_block.data.radiance_inverse_xform * camera_basis;
	vec3 sky_dir = world_to_sky * gl_WorldRayDirectionEXT;

	vec2 border = vec2(scene_data_block.data.radiance_border_size,
			1.0 - scene_data_block.data.radiance_border_size * 2.0);
	vec2 sky_uv = vec3_to_oct_with_border(sky_dir, border);

	float sky_energy = scene_data_block.data.IBL_exposure_normalization * scene_data_block.data.ambient_light_color_energy.a;

	vec3 sky_color = radiance_octmap_sample(sky_uv, 0.0) * sky_energy;

	uint miss_total_bounces = get_total_bounces(ps.packed_bounces_flags);
	uint miss_light_count = uint(get_rt_param(RT_PARAM_LIGHT_COUNT));
	uint miss_dir_count = min(scene_data_block.data.directional_light_count, miss_light_count);
	vec3 world_ray_dir = normalize(gl_WorldRayDirectionEXT);

	// On secondary bounces, directional lights have already been explicitly sampled via NEE.
	// Suppress the baked sun disc spike in radiance_octmap within each directional light's cone
	// by clamping against the surrounding sky dome at the rim of the cone, preventing 2x sun
	// specular double-counting and diffuse bounce fireflies without punching a black hole.
	if (miss_total_bounces > 0u && miss_dir_count > 0u) {
		for (uint i = 0u; i < miss_dir_count; i++) {
			if (rt_lights[i].type != 1u) { // RT_LIGHT_TYPE_DIRECTIONAL
				continue;
			}
			float dlen2 = dot(rt_lights[i].position, rt_lights[i].position);
			if (dlen2 <= 1e-12) {
				continue;
			}
			vec3 to_sun = -rt_lights[i].position * inversesqrt(dlen2);
			float cos_angle = dot(world_ray_dir, to_sun);
			float ring_angle = clamp(max(rt_lights[i].radius * 3.0, 0.10), 0.10, 0.25);
			float cos_ring = cos(ring_angle);
			if (cos_angle > cos_ring) {
				vec3 perp = world_ray_dir - to_sun * cos_angle;
				float plen2 = dot(perp, perp);
				vec3 tangent;
				if (plen2 > 1e-8) {
					tangent = perp * inversesqrt(plen2);
				} else {
					vec3 ref_axis = abs(to_sun.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
					tangent = normalize(cross(ref_axis, to_sun));
				}
				vec3 ring_world_dir = normalize(to_sun * cos_ring + tangent * sin(ring_angle));
				vec2 ring_uv = vec3_to_oct_with_border(world_to_sky * ring_world_dir, border);
				vec3 ring_sky = radiance_octmap_sample(ring_uv, 0.0) * sky_energy;
				float inner_cos = cos(ring_angle * 0.5);
				float fade = smoothstep(inner_cos, cos_ring, cos_angle);
				sky_color = min(sky_color, mix(ring_sky, sky_color, fade));
			}
		}
	}

	if (miss_total_bounces == 0u && (RT_FLAGS & RT_FLAG_FOG_ENABLED) != 0u) {
		vec3 fog_color = scene_data_block.data.fog_light_color;

		if (scene_data_block.data.fog_aerial_perspective > 0.0) {
			vec3 sky_fog = radiance_octmap_sample(sky_uv, 1.0 / MAX_ROUGHNESS_LOD) * sky_energy;
			fog_color = mix(fog_color, sky_fog, scene_data_block.data.fog_aerial_perspective);
		}

		if (scene_data_block.data.fog_sun_scatter > 0.001) {
			for (uint i = 0u; i < miss_dir_count; i++) {
				if (rt_lights[i].type == 1u) { // RT_LIGHT_TYPE_DIRECTIONAL
					float dlen2 = dot(rt_lights[i].position, rt_lights[i].position);
					if (dlen2 > 1e-12) {
						vec3 to_sun = -rt_lights[i].position * inversesqrt(dlen2);
						float light_amount = pow(max(dot(world_ray_dir, to_sun), 0.0), 8.0);
						fog_color += rt_lights[i].emission * light_amount * scene_data_block.data.fog_sun_scatter;
					}
				}
			}
		}

		sky_color = mix(sky_color, fog_color, scene_data_block.data.fog_sky_affect);
	}

	// Composite volumetric fog over the sky on primary rays (matches sky.glsl).
	{
		uint total_bounces = get_total_bounces(ps.packed_bounces_flags);
		float vfog_inv_length = get_rt_param(RT_PARAM_VOLUMETRIC_FOG_INV_LENGTH);
		if (total_bounces == 0u && vfog_inv_length > 0.0) {
			vec2 screen_uv = (vec2(gl_LaunchIDEXT.xy) + vec2(0.5)) / vec2(gl_LaunchSizeEXT.xy);
			vec4 vfog = textureLod(sampler3D(volumetric_fog_texture, radiance_sampler), vec3(screen_uv, 1.0), 0.0);
			float sky_affect = get_rt_param(RT_PARAM_VOLUMETRIC_FOG_SKY_AFFECT);
			if (get_rt_param(RT_PARAM_VOLUMETRIC_FOG_LEGACY_BLEND) > 0.5) {
				sky_color = mix(sky_color, vfog.rgb, (1.0 - vfog.a) * sky_affect);
			} else {
				vec3 fogged_sky = sky_color * vfog.a + vfog.rgb;
				sky_color = mix(sky_color, fogged_sky, sky_affect);
			}
		}
	}

#ifdef DLSS_RR_ENABLED
	{
		uint total_bounces = get_total_bounces(ps.packed_bounces_flags);
		if (total_bounces == 0u && is_sample_zero(ps.packed_bounces_flags)) {
			ivec2 pixel = ivec2(gl_LaunchIDEXT.xy);
			// Tonemap HDR sky radiance into [0, 1) before writing to the RGBA16F diffuse albedo
			// guide; unclamped HDR sky/sun values (>1.0) break DLSS-RR demodulation and cause
			// severe ringing/bleeding around silhouettes against the sun.
			vec3 safe_sky = max(sky_color, vec3(0.0));
			vec3 sky_albedo = safe_sky / (vec3(1.0) + safe_sky);
			imageStore(dlss_rr_diffuse_albedo, pixel, vec4(DLSSRR_encodeDiffuseAlbedo(sky_albedo), 1.0));
			imageStore(dlss_rr_specular_albedo, pixel, vec4(0.0));
			imageStore(dlss_rr_normal_roughness, pixel, vec4(-gl_WorldRayDirectionEXT, 0.0));
			imageStore(dlss_rr_specular_hit_dist, pixel, vec4(-1.0));
		}
	}
#endif

#ifdef RT_DEBUG_ENABLED
	{
		int VIS_MODE = int(get_rt_param(RT_PARAM_VIS_MODE));
		if (VIS_MODE == 20) {
			ps.radiance = vec3(1.0);
		} else if (VIS_MODE == 0) {
			ps.radiance += ps.throughput * sky_color;
		} else {
			ps.radiance = sky_color;
		}
	}
#else
	ps.radiance += ps.throughput * sky_color;
#endif // RT_DEBUG_ENABLED

	path_pack(payload, ps);
}

#[closest_hit]

#version 460

#VERSION_DEFINES

#pragma shader_stage(closest_hit)
#extension GL_EXT_ray_tracing : enable
#extension GL_EXT_ray_query : enable
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_nonuniform_qualifier : require
#ifdef USE_SER
#extension GL_EXT_shader_invocation_reorder : enable
#endif

#define GLSL 1
#define RT_STAGE_CLOSEST_HIT 1

// clang-format off
#include "raytracing_inc.glsl"
#include "../scene_data_inc.glsl"
#include "brdf_inc.glsl"
#include "raytracing_common_inc.glsl"
// clang-format on

#define attribs hit_attribs.bary_or_uv
#define RT_HIT_ATTRIBS_DECLARED

#include "raytracing_hit_inc.glsl"

layout(set = 0, binding = 1) uniform accelerationStructureEXT tlas;
layout(location = 0) rayPayloadInEXT PathPayload payload;

layout(set = 1, binding = 0) uniform texture2D bindless_textures[];

#include "raytracing_samplers_inc.glsl"

// clang-format off
layout(set = 0, binding = 3, std430) readonly buffer GeometryBuffer {
	GeometryData geometries[];
};

layout(set = 0, binding = 4, std430) readonly buffer MotionIndexBuffer {
	int motion_indices[];
};

layout(set = 0, binding = 5, std430) readonly buffer MaterialBuffer {
	MaterialData materials[];
};
// clang-format on

#include "raytracing_lights_inc.glsl"

// clang-format off
layout(set = 0, binding = 32, std430) readonly buffer MotionTransforms {
	InstanceMotionData motion_transforms[];
};
// clang-format on

#ifdef USE_RADIANCE_OCTMAP_ARRAY

layout(set = 0, binding = 7) uniform texture2DArray radiance_octmap;
layout(set = 0, binding = 8) uniform sampler radiance_sampler;

// Array-backed octahedral radiance: roughness selects the prefiltered array
// layer (with a blend between adjacent layers). Ray/hit stages have no
// screen-space derivatives, so the intra-layer mip is fixed at 0.0; roughness is
// represented entirely by the layer selection.
vec3 radiance_octmap_sample(vec2 p_oct_uv, float p_roughness) {
	float layer;
	float blend = modf(clamp(p_roughness, 0.0, 1.0) * MAX_ROUGHNESS_LOD, layer);
	vec3 a = textureLod(sampler2DArray(radiance_octmap, radiance_sampler), vec3(p_oct_uv, layer), 0.0).rgb;
	if (blend <= 0.001 || layer >= MAX_ROUGHNESS_LOD) {
		return a;
	}
	vec3 b = textureLod(sampler2DArray(radiance_octmap, radiance_sampler), vec3(p_oct_uv, min(layer + 1.0, MAX_ROUGHNESS_LOD)), 0.0).rgb;
	return mix(a, b, blend);
}

#else

layout(set = 0, binding = 7) uniform texture2D radiance_octmap;
layout(set = 0, binding = 8) uniform sampler radiance_sampler;

// Single-texture octahedral radiance: roughness maps to the mip LOD.
vec3 radiance_octmap_sample(vec2 p_oct_uv, float p_roughness) {
	return textureLod(sampler2D(radiance_octmap, radiance_sampler), p_oct_uv, clamp(p_roughness, 0.0, 1.0) * MAX_ROUGHNESS_LOD).rgb;
}

#endif // USE_RADIANCE_OCTMAP_ARRAY

// clang-format off
#include "raytracing_material_eval_inc.glsl"
#include "raytracing_closest_hit_common_inc.glsl"
// clang-format on

// ============================================================================
// CUSTOM SHADER GLOBALS (injected by ShaderCompiler for HG1+)
// ============================================================================
#ifdef RT_CUSTOM_HIT_GROUP
#include "raytracing_custom_globals_inc.glsl"
#endif

// ============================================================================
// MAIN
// ============================================================================
void main() {
	HitData h = compute_hit_data();
	write_primary_hit_depth(h.hit_pos);
	write_primary_hit_velocity(h.hit_pos);

#ifdef RT_CUSTOM_HIT_GROUP
	uint rt_geometry_idx = h.geometry_idx;
	vec3 rt_hit_pos = h.hit_pos;
	vec2 rt_uv = h.uv;
	vec4 rt_color = h.color;
	vec3 rt_normal = h.geometry_normal;
	vec3 rt_tangent = h.tangent;
	vec3 rt_bitangent = h.bitangent;
	bool rt_front_face = h.is_front_face;

#include "raytracing_custom_fragment_inc.glsl"

	// Build MaterialResult from fragment outputs (clamp PBR parameters to valid ranges).
	MaterialResult m;
	m.albedo = max(albedo, vec3(0.0));
	m.alpha = saturate(alpha);
	m.roughness = saturate(roughness);
	m.metalness = saturate(metallic);
	m.specular = saturate(specular);
	m.emissive = max(emission, vec3(0.0)) * scene_data_block.data.emissive_exposure_normalization;
	vec3 world_normal = normalize(mat3(inv_view_matrix) * normal); // view space -> world space
	m.normal = world_normal;

	// Apply normal map using the shader's post-fragment tangent frame so any edits to
	// NORMAL / TANGENT / BINORMAL inside fragment() are preserved.
	if (normal_map != vec3(0.5, 0.5, 1.0)) {
		vec3 ts_normal;
		ts_normal.xy = normal_map.xy * 2.0 - 1.0;
		ts_normal.z = sqrt(max(0.0, 1.0 - dot(ts_normal.xy, ts_normal.xy)));
		vec3 world_tangent = normalize(mat3(inv_view_matrix) * tangent);
		vec3 world_binormal = normalize(mat3(inv_view_matrix) * binormal);
		vec3 mapped = world_tangent * ts_normal.x + world_binormal * ts_normal.y + world_normal * ts_normal.z;
		m.normal = normalize(mix(world_normal, mapped, normal_map_depth));
	}

#ifdef RT_DEBUG_ENABLED
	{
		int VIS_MODE = int(get_rt_param(RT_PARAM_VIS_MODE));
		if (VIS_MODE != 0) {
			vec3 V = -gl_WorldRayDirectionEXT;
			float NdotV = max(dot(m.normal, V), 0.0001);
			vec3 orm = vec3(1.0, m.roughness, m.metalness);
			debug_visualize(VIS_MODE, h.geometry_normal, m.normal, normal_map,
					h.tangent, h.bitangent, h.uv, m.albedo, orm, m.metalness, m.roughness, m.specular, m.emissive, V, NdotV);
			return;
		}
	}
#endif // RT_DEBUG_ENABLED
	shade_and_bounce(h, m);
#else
	// HG0: StandardMaterial3D evaluation.
	MaterialData mat = materials[h.geometry_idx];
	vec2 uv = h.uv * mat.uv1_scale + mat.uv1_offset;

	// Normal mapping.
	vec3 tangent_space_normal = vec3(0.0, 0.0, 1.0);
	vec3 final_normal = h.geometry_normal;
	if ((mat.flags & 1u) != 0u) {
		vec3 normal_sample = sample_bindless_texture(mat.normal_texture_idx, uv).rgb;
		tangent_space_normal.xy = normal_sample.xy * 2.0 - 1.0;
		tangent_space_normal.z = sqrt(max(0.0, 1.0 - dot(tangent_space_normal.xy, tangent_space_normal.xy)));
		final_normal = apply_normal_map(h, tangent_space_normal, mat.normal_map_depth);
	}

	// Texture sampling.
	vec4 albedo_tex = sample_material_texture(mat.albedo_texture_idx, uv, mat.flags);
	vec3 albedo = albedo_tex.rgb * mat.albedo_color.rgb;
	if ((mat.flags & (1u << 7)) != 0u) {
		GeometryData vc_geom = geometries[h.geometry_idx];
		uint vc_i0, vc_i1, vc_i2;
		get_triangle_indices(vc_geom, vc_i0, vc_i1, vc_i2);
		vec3 vc_bary = vec3(1.0 - attribs.x - attribs.y, attribs.x, attribs.y);
		vec3 vcol = fetch_color(vc_geom, vc_i0, vc_i1, vc_i2, vc_bary).rgb;
		if ((mat.flags & (1u << 14)) != 0u) {
			vcol = mix(pow((vcol + vec3(0.055)) * (1.0 / 1.055), vec3(2.4)), vcol * (1.0 / 12.92), lessThan(vcol, vec3(0.04045)));
		}
		albedo *= vcol;
	}

	vec3 orm = vec3(1.0, 1.0, 1.0);
	float roughness = saturate(mat.roughness);
	float metalness = saturate(mat.metallic);
	if ((mat.flags & (1u << 4)) != 0u) {
		// ORMMaterial3D: R=AO, G=Roughness, B=Metallic.
		orm = sample_material_texture(mat.orm_texture_idx, uv, mat.flags).rgb;
		roughness = saturate(orm.g * mat.roughness);
		metalness = saturate(orm.b * mat.metallic);
	} else {
		if ((mat.flags & (1u << 5)) != 0u) {
			vec4 r_sample = sample_material_texture(mat.orm_texture_idx, uv, mat.flags);
			uint r_ch = (mat.flags >> 8u) & 7u;
			float r_tex = (r_ch == 0u) ? r_sample.r : ((r_ch == 1u) ? r_sample.g : ((r_ch == 2u) ? r_sample.b : ((r_ch == 3u) ? r_sample.a : dot(r_sample.rgb, vec3(0.3333333)))));
			roughness = saturate(r_tex * mat.roughness);
			orm.g = r_tex;
		}
		if ((mat.flags & (1u << 6)) != 0u) {
			vec4 m_sample = sample_material_texture(mat.metallic_texture_idx, uv, mat.flags);
			uint m_ch = (mat.flags >> 11u) & 7u;
			float m_tex = (m_ch == 0u) ? m_sample.r : ((m_ch == 1u) ? m_sample.g : ((m_ch == 2u) ? m_sample.b : ((m_ch == 3u) ? m_sample.a : dot(m_sample.rgb, vec3(0.3333333)))));
			metalness = saturate(m_tex * mat.metallic);
			orm.b = m_tex;
		}
	}

	// The emission colour and strength stand on their own; an emission texture, when
	// present, modulates them. Gating the whole term on the texture flag would drop
	// emission entirely for any material that has it enabled but uses no texture.
	vec3 emissive = mat.emission_color * mat.emission_strength;
	if ((mat.flags & 2u) != 0u) {
		emissive *= sample_material_texture(mat.emission_texture_idx, uv, mat.flags).rgb;
	}
	emissive *= scene_data_block.data.emissive_exposure_normalization;

	// Build MaterialResult.
	MaterialResult m;
	m.albedo = albedo;
	m.alpha = albedo_tex.a * mat.albedo_color.a;
	m.roughness = roughness;
	m.metalness = metalness;
	m.specular = mat.specular;
	m.emissive = emissive;
	m.normal = final_normal;

#ifdef RT_DEBUG_ENABLED
	{
		int VIS_MODE = int(get_rt_param(RT_PARAM_VIS_MODE));
		if (VIS_MODE != 0) {
			vec3 V = -gl_WorldRayDirectionEXT;
			float NdotV = max(dot(m.normal, V), 0.0001);
			debug_visualize(VIS_MODE, h.geometry_normal, final_normal, tangent_space_normal,
					h.tangent, h.bitangent, uv, albedo, orm, metalness, roughness, mat.specular, emissive, V, NdotV);
			return;
		}
	}
#endif // RT_DEBUG_ENABLED
	shade_and_bounce(h, m);
#endif
}

#[any_hit]

#version 460

#VERSION_DEFINES

#pragma shader_stage(any_hit)
#extension GL_EXT_ray_tracing : enable
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_nonuniform_qualifier : require

#define GLSL 1
#define RT_STAGE_ANY_HIT 1

// clang-format off
#include "raytracing_inc.glsl"
#include "../scene_data_inc.glsl"
#include "raytracing_common_inc.glsl"
// clang-format on

#define attribs hit_attribs.bary_or_uv
#define RT_HIT_ATTRIBS_DECLARED

#include "raytracing_hit_inc.glsl"

layout(location = 0) rayPayloadInEXT PathPayload payload;

// clang-format off
layout(set = 0, binding = 3, std430) readonly buffer GeometryBuffer {
	GeometryData geometries[];
};

layout(set = 0, binding = 4, std430) readonly buffer MotionIndexBuffer {
	int motion_indices[];
};

layout(set = 0, binding = 5, std430) readonly buffer MaterialBuffer {
	MaterialData materials[];
};
// clang-format on

layout(set = 1, binding = 0) uniform texture2D bindless_textures[];

#include "raytracing_samplers_inc.glsl"

// clang-format off
layout(set = 0, binding = 32, std430) readonly buffer MotionTransforms {
	InstanceMotionData motion_transforms[];
};
// clang-format on

// ============================================================================
// CUSTOM SHADER GLOBALS (injected for per-HG any-hit)
// ============================================================================
#ifdef RT_CUSTOM_HIT_GROUP
#include "raytracing_custom_globals_inc.glsl"
#endif

void main() {
	uint geometry_idx = gl_InstanceCustomIndexEXT;
	GeometryData geom = geometries[geometry_idx];

	uint i0, i1, i2;
	get_triangle_indices(geom, i0, i1, i2);
	vec3 bary = vec3(1.0 - attribs.x - attribs.y, attribs.x, attribs.y);

#ifdef RT_CUSTOM_HIT_GROUP
	// Compute hit data inline (cannot include closest_hit_common_inc here).
	uint rt_geometry_idx = geometry_idx;
	vec2 rt_uv = fetch_uv(geom, i0, i1, i2, bary);
	TBNResult ah_tbn = fetch_tbn(geom, i0, i1, i2, bary);

	mat3 obj_to_world = mat3(gl_ObjectToWorldEXT);
	mat3 normal_matrix = transpose(mat3(gl_WorldToObjectEXT));
	float handedness = (determinant(obj_to_world) < 0.0) ? -1.0 : 1.0;

	vec3 rt_wn = normal_matrix * ah_tbn.normal;
	float rt_wn_len2 = dot(rt_wn, rt_wn);
	vec3 rt_normal = (rt_wn_len2 > 1e-12) ? (rt_wn * inversesqrt(rt_wn_len2)) : vec3(0.0, 1.0, 0.0);
	vec3 rt_wt = obj_to_world * ah_tbn.tangent;
	rt_wt -= rt_normal * dot(rt_wt, rt_normal);
	float rt_wt_len2 = dot(rt_wt, rt_wt);
	vec3 rt_tangent = (rt_wt_len2 > 1e-12) ? (rt_wt * inversesqrt(rt_wt_len2)) : normalize(cross(abs(rt_normal.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), rt_normal));
	vec3 rt_bitangent = cross(rt_normal, rt_tangent) * (ah_tbn.bitangent_sign * handedness);

	bool rt_front_face = (gl_HitKindEXT == gl_HitKindFrontFacingTriangleEXT);
	if (!rt_front_face) {
		rt_normal = -rt_normal;
	}

	vec3 rt_hit_pos = gl_WorldRayOriginEXT + gl_WorldRayDirectionEXT * gl_HitTEXT;
	vec4 rt_color = fetch_color(geom, i0, i1, i2, bary);

#include "raytracing_custom_fragment_inc.glsl"

	if (alpha_scissor_threshold > 0.0 && alpha < alpha_scissor_threshold) {
		ignoreIntersectionEXT;
	}
#else
	// HG0: Standard material alpha test (respects point filtering and alpha_scissor_threshold).
	vec2 uv = fetch_uv(geom, i0, i1, i2, bary);
	MaterialData mat = materials[geometry_idx];
	uv = uv * mat.uv1_scale + mat.uv1_offset;
	float alpha = ((mat.flags & 4u) != 0u)
			? texture(sampler2D(bindless_textures[nonuniformEXT(mat.albedo_texture_idx)], SAMPLER_NEAREST_REPEAT), uv).a
			: texture(sampler2D(bindless_textures[nonuniformEXT(mat.albedo_texture_idx)], SAMPLER_LINEAR_WITH_MIPMAPS_REPEAT), uv).a;
	alpha *= mat.albedo_color.a;
	float threshold = ((mat.flags & 8u) != 0u) ? (float(mat.flags >> 16u) / 65535.0) : 0.5;

	if (alpha < threshold) {
		ignoreIntersectionEXT;
	}
#endif
}

#[intersection]

#version 460

#VERSION_DEFINES

#pragma shader_stage(intersection)
#extension GL_EXT_ray_tracing : enable
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_ARB_gpu_shader_int64 : require
#extension GL_EXT_nonuniform_qualifier : require

#define GLSL 1
#define RT_STAGE_INTERSECTION 1

// clang-format off
#include "raytracing_inc.glsl"
#include "../scene_data_inc.glsl"
#include "raytracing_data_inc.glsl"
#include "raytracing_common_inc.glsl"
// clang-format on

// Write all attributes and report the intersection. Transparently delta-compresses
// PREV_POSITION into spare .w bytes of packed_normal/tangent + prev_pos_delta_yz.
#define report_intersection(t_hit, kind)                                                      \
	{                                                                                         \
		vec3 _obj_hit = gl_ObjectRayOriginEXT + gl_ObjectRayDirectionEXT * (t_hit);           \
		vec3 _delta = any(isnan(m_PREV_POSITION)) ? vec3(0.0) : (m_PREV_POSITION - _obj_hit); \
		uint _n4 = packSnorm4x8(vec4(m_HIT_NORMAL, 0.0));                                     \
		uint _t4 = packSnorm4x8(vec4(m_HIT_TANGENT, 0.0));                                    \
		uint _dx = packHalf2x16(vec2(_delta.x, 0.0));                                         \
		hit_attribs.bary_or_uv = m_HIT_UV;                                                    \
		hit_attribs.packed_normal = (_n4 & 0x00FFFFFFu) | ((_dx & 0xFFu) << 24u);             \
		hit_attribs.packed_tangent = (_t4 & 0x00FFFFFFu) | (((_dx >> 8u) & 0xFFu) << 24u);    \
		hit_attribs.prev_pos_delta_yz = packHalf2x16(vec2(_delta.y, _delta.z));               \
		reportIntersectionEXT(t_hit, kind);                                                   \
	}

#ifdef RT_CUSTOM_HIT_GROUP

// clang-format off
layout(set = 0, binding = 3, std430) readonly buffer GeometryBuffer {
	GeometryData geometries[];
};

layout(set = 0, binding = 5, std430) readonly buffer MaterialBuffer {
	MaterialData materials[];
};
// clang-format on

layout(set = 1, binding = 0) uniform texture2D bindless_textures[];

#include "raytracing_samplers_inc.glsl"

layout(buffer_reference, std140) readonly buffer CustomMaterialUniforms{
	/* RT_CUSTOM_UNIFORM_MEMBERS */
};

/* RT_CUSTOM_TEXTURE_DEFINES */

// File-scope built-ins accessible from user helper functions in globals.
float global_time = scene_data_block.data.time;
float global_prev_time = 0.0;
mat4 read_model_matrix = mat4(0.0);
mat4 m_INV_MODEL_MATRIX = mat4(0.0);
mat4 read_view_matrix = transpose(mat4(scene_data_block.data.view_matrix[0], scene_data_block.data.view_matrix[1], scene_data_block.data.view_matrix[2], vec4(0.0, 0.0, 0.0, 1.0)));
mat4 inv_view_matrix = transpose(mat4(scene_data_block.data.inv_view_matrix[0], scene_data_block.data.inv_view_matrix[1], scene_data_block.data.inv_view_matrix[2], vec4(0.0, 0.0, 0.0, 1.0)));
mat4 projection_matrix = scene_data_block.data.projection_matrix;
mat4 inv_projection_matrix = scene_data_block.data.inv_projection_matrix;
vec2 read_viewport_size = scene_data_block.data.viewport_size;
float m_Z_NEAR = scene_data_block.data.z_near;
float m_Z_FAR = scene_data_block.data.z_far;

uint64_t _rt_material_address;
#define material CustomMaterialUniforms(_rt_material_address)

/* RT_CUSTOM_INTERSECTION_GLOBALS */

#endif

void main() {
#ifdef RT_CUSTOM_HIT_GROUP
	// Writable outputs.
	vec2 m_HIT_UV = vec2(0.0);
	vec3 m_HIT_NORMAL = vec3(0.0, 1.0, 0.0);
	vec3 m_HIT_TANGENT = vec3(1.0, 0.0, 0.0);
	vec3 m_PREV_POSITION = vec3(uintBitsToFloat(0x7FC00000u)); // NaN sentinel = not set.

	// Per-invocation built-ins (require RT intrinsics, only available in main).
	vec3 m_ORIGIN = gl_ObjectRayOriginEXT;
	vec3 m_DIRECTION = gl_ObjectRayDirectionEXT;
	vec3 m_WORLD_ORIGIN = gl_WorldRayOriginEXT;
	vec3 m_WORLD_DIRECTION = gl_WorldRayDirectionEXT;
	float m_T_MIN = gl_RayTminEXT;
	float m_T_MAX = gl_RayTmaxEXT;
	global_prev_time = scene_data_block.prev_data.time;

	// Resolve custom material uniforms via BDA (assigns file-scope address).
	uint rt_geometry_idx = gl_InstanceCustomIndexEXT;
	MaterialData rt_mat = materials[rt_geometry_idx];
	_rt_material_address = rt_mat.uniform_address;

	// Per-primitive AABB bounds (available when expose_aabb_bounds is enabled).
	GeometryData rt_geom = geometries[rt_geometry_idx];
	vec3 m_AABB_MIN = vec3(0.0);
	vec3 m_AABB_MAX = vec3(0.0);
	if (rt_geom.vertex_address != 0ul) {
		FloatBuffer aabb_buf = FloatBuffer(rt_geom.vertex_address);
		int base = int(gl_PrimitiveID) * 6;
		m_AABB_MIN = vec3(aabb_buf.v[base + 0], aabb_buf.v[base + 1], aabb_buf.v[base + 2]);
		m_AABB_MAX = vec3(aabb_buf.v[base + 3], aabb_buf.v[base + 4], aabb_buf.v[base + 5]);
	}

	mat4 rt_aabb_xform;
	mat4 rt_inv_aabb_xform;
	get_aabb_compression_xforms(rt_geom, rt_aabb_xform, rt_inv_aabb_xform);
	read_model_matrix = mat4(gl_ObjectToWorldEXT) * rt_inv_aabb_xform;
	m_INV_MODEL_MATRIX = rt_aabb_xform * mat4(gl_WorldToObjectEXT);

	/* RT_CUSTOM_INTERSECTION_CODE */

#else
	// Base-variant fallback: never executed at runtime (the intersection
	// stage is always rebuilt per-HG with RT_CUSTOM_HIT_GROUP defined).
	// Only touch unconditional HitAttribs fields so the base variant parses.
	hit_attribs.bary_or_uv = vec2(0.0);
	reportIntersectionEXT(gl_RayTminEXT, 0u);
#endif
}
