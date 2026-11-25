#[compute]

#version 450

#VERSION_DEFINES

#include "volumetric_cloud_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 1) uniform restrict writeonly image2D raw_color_out;
layout(rg32f, set = 0, binding = 2) uniform restrict writeonly image2D raw_depth_out;
layout(set = 0, binding = 3) uniform sampler2D depth_tex;
layout(set = 0, binding = 4) uniform sampler2D sky_lut;
layout(set = 0, binding = 5) uniform sampler2D weather_tex;
layout(set = 0, binding = 6) uniform sampler3D shape_tex;
layout(set = 0, binding = 7) uniform sampler3D detail_tex;
layout(set = 0, binding = 8) uniform sampler2D height_profile_1_tex;
layout(set = 0, binding = 9) uniform sampler2D height_profile_2_tex;
layout(set = 0, binding = 10) uniform sampler2D transmittance_lut;
layout(set = 0, binding = 11) uniform sampler2D cloud_shadow_map;

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(px, vc.render_size))) {
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / vec2(vc.render_size);
	vec2 ndc = uv * 2.0 - 1.0;

	// Reconstruct world-space ray direction.
	vec4 view_far = vc.inv_projection * vec4(ndc, 0.0, 1.0);
	view_far.xyz /= view_far.w;
	vec3 rd = normalize(mat3(vc.cam_transform) * normalize(view_far.xyz));

	// Reconstruct linear scene distance from reverse-Z depth buffer (0.0 = sky/far).
	float raw_z = textureLod(depth_tex, uv, 0.0).r;
	float scene_dist = 200000.0;
	if (raw_z > 1e-6) {
		vec4 view_p = vc.inv_projection * vec4(ndc, raw_z, 1.0);
		view_p.xyz /= view_p.w;
		scene_dist = length(view_p.xyz);
	}

	float jitter = vc_temporal_jitter(px, vc.frame_index);
	float cloud_dist = scene_dist;
	vec4 cloud = vc_march_cloud(vc.cam_pos, rd, scene_dist, jitter, sky_lut, weather_tex, shape_tex, detail_tex, height_profile_1_tex, height_profile_2_tex, transmittance_lut, cloud_dist);
	vec4 shafts = vc_march_god_rays(vc.cam_pos, rd, scene_dist, jitter, transmittance_lut, cloud_shadow_map);
	cloud.rgb = cloud.rgb * shafts.a + shafts.rgb;
	cloud.a *= shafts.a;

	imageStore(raw_color_out, px, cloud);
	imageStore(raw_depth_out, px, vec4(cloud_dist, scene_dist, 0.0, 0.0));
}
