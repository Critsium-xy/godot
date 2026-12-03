// Shared defines and common bindings for all RT shader stages.
// Include AFTER raytracing_inc.glsl and scene_data_inc.glsl.
// The includer must set exactly one of RT_STAGE_{RAYGEN,MISS,CLOSEST_HIT,ANY_HIT,INTERSECTION}.

// Specialization constant (compile-time feature flags only).
// Sample count and max bounces are read dynamically from the rt_params UBO
// so slider edits never recompile shaders or allocate new RT pipelines.
layout(constant_id = 0) const uint RT_FLAGS = 0u;

#define RT_FLAG_DLSS_RR_ENABLED (1u << 1)
#define RT_FLAG_FOG_ENABLED (1u << 2)

#define RT_GET_SAMPLE_COUNT() max(1u, uint(get_rt_param(RT_PARAM_SAMPLE_COUNT)))
#define RT_GET_MAX_BOUNCES() clamp(uint(get_rt_param(RT_PARAM_MAX_BOUNCES)), 1u, 8u)

// Cull back faces by default; double-sided instances override via CULL_DISABLE flag.
#define RT_RAY_FLAGS gl_RayFlagsCullBackFacingTrianglesEXT

layout(set = 0, binding = 2, std140) uniform SceneDataBlock {
	SceneData data;
	SceneData prev_data;
}
scene_data_block;

layout(set = 0, binding = 14, std430) readonly buffer GlobalShaderUniformData {
	vec4 data[];
}
global_shader_uniforms;

#ifndef RT_STAGE_ANY_HIT

layout(set = 0, binding = 6, std140) uniform RaytracingParams {
	vec4 rt_params[4];
	mat4 prev_vp_unjittered;
	mat4 curr_vp_unjittered;
};

float get_rt_param(uint idx) {
	return rt_params[idx >> 2u][idx & 3u];
}

/// Project a world-space point to UV through an unjittered VP.
vec2 project_uv(vec3 world_pos, mat4 vp) {
	vec4 clip = vp * vec4(world_pos, 1.0);
	float inv_w = (abs(clip.w) > 1e-6) ? (1.0 / clip.w) : 0.0;
	return clip.xy * inv_w * 0.5 + 0.5;
}

#ifdef DLSS_RR_ENABLED
layout(set = 0, binding = 9, rgba16f) uniform image2D dlss_rr_diffuse_albedo;
layout(set = 0, binding = 10, rgba16f) uniform image2D dlss_rr_specular_albedo;
layout(set = 0, binding = 11, rgba8_snorm) uniform image2D dlss_rr_normal_roughness;
layout(set = 0, binding = 12, r16f) uniform image2D dlss_rr_specular_hit_dist;
#endif

// Binding 14 is reserved for GlobalShaderUniformData (declared above).
// Samplers occupy 16-27 (see raytracing_samplers_inc.glsl); velocity and
// volumetric fog sit past them so we do not collide with either.
layout(set = 0, binding = 28, rg16f) uniform image2D rt_velocity_image;
layout(set = 0, binding = 29) uniform texture3D volumetric_fog_texture;
layout(set = 0, binding = 15, r32f) uniform image2D rt_depth_image;

// ============================================================================
// Shared Light Buffer & Rectangular Area Light Helpers (112 bytes, std430)
// ============================================================================
#define RT_LIGHT_TYPE_OMNI 0u // Point light with radius (soft shadows)
#define RT_LIGHT_TYPE_DIRECTIONAL 1u // Sun/moon with angular size
#define RT_LIGHT_TYPE_AREA 2u // Rectangular area light (single-sided)
#define RT_LIGHT_TYPE_SPOT 3u // Spot light with cone falloff

struct RTLightData {
	vec3 position; // World pos (omni/spot/area) or direction (directional).
	uint type; // RT_LIGHT_TYPE_*.
	vec3 emission; // HDR emission color (color * energy).
	float radius; // Light size (omni/spot) or angular radius (directional).
	float attenuation; // Attenuation exponent (2=inverse-square, 1=linear).
	float inv_max_range; // 1/range (-1 = infinite).
	float max_range_squared; // range^2 (0 = infinite).
	float specular_amount; // Godot specular multiplier.
	float indirect_energy; // Godot indirect energy multiplier.
	float inv_spot_attenuation; // Spot cone softness.
	float cos_spot_angle; // Cosine of spot cone half-angle.
	float shadow_enabled; // > 0.5 when light casts shadows, 0.0 when shadows disabled.
	vec3 spot_direction; // Spot direction or Area light emission normal (normalized, world space).
	float _pad1;
	vec3 area_width; // World-space area width vector (basis.x * size.x).
	uint area_texture_idx; // Bindless texture index, or 0xFFFFFFFFu if untextured.
	vec3 area_height; // World-space area height vector (basis.y * size.y).
	float _pad2;
};

#ifndef RT_LIGHT_BUFFER_BINDING
#define RT_LIGHT_BUFFER_BINDING 13
#endif

layout(set = 0, binding = RT_LIGHT_BUFFER_BINDING, std430) readonly buffer LightBuffer {
	RTLightData rt_lights[];
};

// Distance squared from shading point p to closest point on rectangular area light.
float area_light_closest_dist_sq(vec3 p, RTLightData light) {
	float w_len = length(light.area_width);
	float h_len = length(light.area_height);
	if (w_len <= 1e-5 || h_len <= 1e-5) {
		return 1e20;
	}
	vec3 ex = light.area_width / w_len;
	vec3 ey = light.area_height / h_len;
	vec3 rel = p - light.position;
	float lx = clamp(dot(rel, ex), -0.5 * w_len, 0.5 * w_len);
	float ly = clamp(dot(rel, ey), -0.5 * h_len, 0.5 * h_len);
	vec3 closest = light.position + lx * ex + ly * ey;
	vec3 diff = p - closest;
	return dot(diff, diff);
}

// Forward+ LTC-compatible windowed attenuation for area lights.
// Solid angle already includes 1/d^2, so multiply raw attenuation by d^2 (matching scene_forward_lights_inc.glsl).
float area_light_attenuation_ltc(float dist, float inv_max_range, float decay) {
	float d = max(dist, 0.0001);
	float atten = min(pow(d, 2.0 - decay), 10000.0);
	if (inv_max_range >= 0.0) {
		float nd = d * inv_max_range;
		nd *= nd;
		nd *= nd; // nd^4
		nd = max(1.0 - nd, 0.0);
		nd *= nd; // nd^2 window
		return atten * nd;
	}
	return atten;
}

// Urena et al. 2013 spherical rectangle solid angle (exact Omega subtended at point p).
float area_light_solid_angle(vec3 p, RTLightData light) {
	float w_len = length(light.area_width);
	float h_len = length(light.area_height);
	if (w_len <= 1e-5 || h_len <= 1e-5) {
		return 0.0;
	}
	vec3 ex = light.area_width / w_len;
	vec3 ey = light.area_height / h_len;
	vec3 ez = cross(ex, ey);
	vec3 s = light.position - 0.5 * light.area_width - 0.5 * light.area_height;
	vec3 d = s - p;
	float x0 = dot(d, ex);
	float y0 = dot(d, ey);
	float z0 = dot(d, ez);
	if (z0 > 0.0) {
		ez = -ez;
		z0 = -z0;
	}
	if (abs(z0) <= 1e-4) {
		return 0.0;
	}
	float x1 = x0 + w_len;
	float y1 = y0 + h_len;
	vec3 v00 = vec3(x0, y0, z0);
	vec3 v01 = vec3(x0, y1, z0);
	vec3 v10 = vec3(x1, y0, z0);
	vec3 v11 = vec3(x1, y1, z0);
	vec3 n0 = normalize(cross(v00, v10));
	vec3 n1 = normalize(cross(v10, v11));
	vec3 n2 = normalize(cross(v11, v01));
	vec3 n3 = normalize(cross(v01, v00));
	float g0 = acos(clamp(-dot(n0, n1), -1.0, 1.0));
	float g1 = acos(clamp(-dot(n1, n2), -1.0, 1.0));
	float g2 = acos(clamp(-dot(n2, n3), -1.0, 1.0));
	float g3 = acos(clamp(-dot(n3, n0), -1.0, 1.0));
	return max(g0 + g1 + g2 + g3 - 2.0 * PI, 0.0);
}

// Urena et al. 2013 spherical rectangle uniform solid-angle sampling.
bool area_light_sample_spherical_rect(vec3 p, RTLightData light, vec2 u, out vec3 out_pos, out vec2 out_uv, out float out_solid_angle) {
	out_pos = light.position;
	out_uv = vec2(0.5);
	out_solid_angle = 0.0;

	float w_len = length(light.area_width);
	float h_len = length(light.area_height);
	if (w_len <= 1e-5 || h_len <= 1e-5) {
		return false;
	}
	vec3 ex = light.area_width / w_len;
	vec3 ey = light.area_height / h_len;
	vec3 ez = cross(ex, ey);
	vec3 s = light.position - 0.5 * light.area_width - 0.5 * light.area_height;
	vec3 d = s - p;
	float x0 = dot(d, ex);
	float y0 = dot(d, ey);
	float z0 = dot(d, ez);
	if (z0 > 0.0) {
		ez = -ez;
		z0 = -z0;
	}
	if (abs(z0) <= 1e-4) {
		return false;
	}
	float x1 = x0 + w_len;
	float y1 = y0 + h_len;
	vec3 v00 = vec3(x0, y0, z0);
	vec3 v01 = vec3(x0, y1, z0);
	vec3 v10 = vec3(x1, y0, z0);
	vec3 v11 = vec3(x1, y1, z0);
	vec3 n0 = normalize(cross(v00, v10));
	vec3 n1 = normalize(cross(v10, v11));
	vec3 n2 = normalize(cross(v11, v01));
	vec3 n3 = normalize(cross(v01, v00));
	float g0 = acos(clamp(-dot(n0, n1), -1.0, 1.0));
	float g1 = acos(clamp(-dot(n1, n2), -1.0, 1.0));
	float g2 = acos(clamp(-dot(n2, n3), -1.0, 1.0));
	float g3 = acos(clamp(-dot(n3, n0), -1.0, 1.0));
	float b0 = n0.z;
	float b1 = n2.z;
	float b0sq = b0 * b0;
	float k = 2.0 * PI - g2 - g3;
	float S = g0 + g1 - k;
	if (S <= 1e-6) {
		return false;
	}

	float au = u.x * S + k;
	float sin_au = sin(au);
	if (abs(sin_au) < 1e-7) {
		sin_au = (sin_au >= 0.0) ? 1e-7 : -1e-7;
	}
	float fu = (cos(au) * b0 - b1) / sin_au;
	float cu = clamp((fu >= 0.0 ? 1.0 : -1.0) / sqrt(fu * fu + b0sq), -1.0, 1.0);
	float xu = -(cu * z0) / max(sqrt(max(0.0, 1.0 - cu * cu)), 1e-7);
	xu = clamp(xu, x0, x1);

	float d_sq = xu * xu + z0 * z0;
	float h0 = y0 / sqrt(d_sq + y0 * y0);
	float h1 = y1 / sqrt(d_sq + y1 * y1);
	float hv = h0 + u.y * (h1 - h0);
	float hv2 = hv * hv;
	float yv = (hv2 < 1.0 - 1e-7) ? (hv * sqrt(d_sq) / sqrt(1.0 - hv2)) : y1;
	yv = clamp(yv, y0, y1);

	out_pos = p + xu * ex + yv * ey + z0 * ez;
	out_uv = vec2((xu - x0) / w_len, 1.0 - (yv - y0) / h_len);
	out_solid_angle = S;
	return true;
}

// Analytic front-face ray-rectangle intersection for specular/MIS area light visibility.
bool area_light_intersect(vec3 ray_origin, vec3 ray_dir, float t_max, RTLightData light, out float out_t, out vec2 out_uv) {
	out_t = t_max;
	out_uv = vec2(0.5);
	float w_len = length(light.area_width);
	float h_len = length(light.area_height);
	if (w_len <= 1e-5 || h_len <= 1e-5) {
		return false;
	}
	vec3 ln = light.spot_direction;
	// Ray must approach the emitting front face (ray_dir opposite to light normal).
	float denom = dot(ray_dir, ln);
	if (denom >= -1e-6) {
		return false;
	}
	// Origin must be on the emitting side of the plane.
	vec3 oc = light.position - ray_origin;
	float t = dot(oc, ln) / denom;
	if (t <= 0.001 || t >= t_max) {
		return false;
	}
	vec3 hit = ray_origin + ray_dir * t;
	vec3 rel = hit - light.position;
	vec3 ex = light.area_width / w_len;
	vec3 ey = light.area_height / h_len;
	float u_coord = dot(rel, ex) / w_len + 0.5;
	float v_coord = 0.5 - dot(rel, ey) / h_len;
	if (u_coord < 0.0 || u_coord > 1.0 || v_coord < 0.0 || v_coord > 1.0) {
		return false;
	}
	out_t = t;
	out_uv = vec2(u_coord, v_coord);
	return true;
}

// ============================================================================
// DLSS-RR G-buffer helpers (Karis EnvBRDF approximation)
// ============================================================================

vec3 DLSSRR_envBRDFApprox(vec3 specularColor, float roughness, float NdotV) {
	const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
	const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
	vec4 r = roughness * c0 + c1;
	float a004 = min(r.x * r.x, exp2(-9.28 * NdotV)) * r.x + r.y;
	vec2 AB = vec2(-1.04, 1.04) * a004 + r.zw;
	return specularColor * AB.x + AB.y;
}

vec3 DLSSRR_computeDiffuseAlbedo(vec3 baseColor, float metalness) {
	return baseColor * (1.0 - metalness);
}

vec3 DLSSRR_computeSpecularAlbedo(vec3 baseColor, float metalness, float dielectricF0, float roughness, float NdotV) {
	vec3 F0 = mix(vec3(dielectricF0), baseColor, metalness);
	return DLSSRR_envBRDFApprox(F0, roughness, NdotV);
}

vec3 DLSSRR_encodeDiffuseAlbedo(vec3 diffuseAlbedo) {
	return clamp(diffuseAlbedo, vec3(0.04), vec3(1.0));
}

#if defined(RT_STAGE_MISS) || defined(RT_STAGE_CLOSEST_HIT)
#ifdef USE_RADIANCE_OCTMAP_ARRAY
layout(set = 0, binding = 7) uniform texture2DArray radiance_octmap;
layout(set = 0, binding = 8) uniform sampler radiance_sampler;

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

vec3 radiance_octmap_sample(vec2 p_oct_uv, float p_roughness) {
	return textureLod(sampler2D(radiance_octmap, radiance_sampler), p_oct_uv, clamp(p_roughness, 0.0, 1.0) * MAX_ROUGHNESS_LOD).rgb;
}
#endif
#endif

#endif // !RT_STAGE_ANY_HIT

// Shared hitAttributeEXT layout for all hit-group stages.
// Vulkan requires every shader in a hit group to agree on this layout.
#if defined(RT_STAGE_CLOSEST_HIT) || defined(RT_STAGE_ANY_HIT) || defined(RT_STAGE_INTERSECTION)
struct HitAttribs {
	vec2 bary_or_uv;
#ifdef ENABLE_INTERSECTION_SHADERS
	uint packed_normal; // xyz: snorm8 normal,  w: delta.x FP16 low byte.
	uint packed_tangent; // xyz: snorm8 tangent, w: delta.x FP16 high byte.
	uint prev_pos_delta_yz; // packHalf2x16(delta.y, delta.z).
#endif
};
hitAttributeEXT HitAttribs hit_attribs;
#endif
