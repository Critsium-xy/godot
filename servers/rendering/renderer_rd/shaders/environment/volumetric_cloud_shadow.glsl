#[compute]

#version 450

#VERSION_DEFINES

#include "volumetric_cloud_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(r16f, set = 0, binding = 1) uniform restrict writeonly image2D shadow_map_out;
layout(set = 0, binding = 2) uniform sampler2D weather_tex;
layout(set = 0, binding = 3) uniform sampler3D shape_tex;
layout(set = 0, binding = 4) uniform sampler3D detail_tex;
layout(set = 0, binding = 5) uniform sampler2D height_profile_1_tex;
layout(set = 0, binding = 6) uniform sampler2D height_profile_2_tex;

layout(push_constant, std430) uniform ShadowPushConstant {
	vec2 center_xz;
	float radius;
	float strength;
	int shadow_size;
	float _pad0;
	float _pad1;
	float _pad2;
}
sp;

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (px.x >= sp.shadow_size || px.y >= sp.shadow_size) {
		return;
	}

	float sun_up = smoothstep(0.01, 0.14, vc.sun_direction.y);
	if (sun_up <= 0.001 || sp.strength <= 0.001) {
		imageStore(shadow_map_out, px, vec4(1.0, 0.0, 0.0, 0.0));
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / float(sp.shadow_size);
	vec2 hit_xz = sp.center_xz + (uv - 0.5) * (2.0 * sp.radius);

	// Account for planetary curvature at the horizontal cloud_floor reference point.
	float thickness = max(vc.cloud_ceiling - vc.cloud_floor, 10.0);
	float dy = max(vc.sun_direction.y, 0.12);
	float march_len = thickness / dy;

	const int SHADOW_STEPS = 16;
	float ds = march_len / float(SHADOW_STEPS);
	vec3 ro = vec3(hit_xz.x, vc.cloud_floor, hit_xz.y);
	vec3 rd = vc.sun_direction;

	float od = 0.0;
	for (int i = 0; i < SHADOW_STEPS; ++i) {
		float t = (float(i) + 0.5) * ds;
		vec3 pos = ro + rd * t;
		float d = vc_sample_density(pos, false, weather_tex, shape_tex, detail_tex, height_profile_1_tex, height_profile_2_tex);
		od += d * ds;
	}

	float sigma_shadow = (3000.0 / thickness) * 0.018 * vc.light_absorption;
	float trans = exp(-od * sigma_shadow);

	// Smooth border fade near the outer 8% of the shadow map so coverage never hard-clips.
	vec2 edge = smoothstep(vec2(0.0), vec2(0.08), uv) * smoothstep(vec2(1.0), vec2(0.92), uv);
	float mask = sp.strength * sun_up * edge.x * edge.y;
	float shadow_val = mix(1.0, trans, mask);

	imageStore(shadow_map_out, px, vec4(shadow_val, 0.0, 0.0, 0.0));
}
