#[compute]

#version 450

#VERSION_DEFINES

#include "../oct_inc.glsl"
#include "volumetric_cloud_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 1) uniform image2D sky_octmap_io;
layout(set = 0, binding = 2) uniform sampler2D sky_lut;
layout(set = 0, binding = 3) uniform sampler2D weather_tex;
layout(set = 0, binding = 4) uniform sampler3D shape_tex;
layout(set = 0, binding = 5) uniform sampler3D detail_tex;
layout(set = 0, binding = 6) uniform sampler2D height_profile_1_tex;
layout(set = 0, binding = 7) uniform sampler2D height_profile_2_tex;
layout(set = 0, binding = 8) uniform sampler2D transmittance_lut;

layout(push_constant, std430) uniform SkyOctmapPushConstant {
	ivec2 map_size;
	float border_size_y; // 1.0 - uv_border_size * 2.0
	float exposure_scale; // luminance_multiplier * brightness_multiplier
}
so;

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(px, so.map_size))) {
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / vec2(so.map_size);
	vec3 rd = oct_to_vec3_with_border(uv, so.border_size_y);

	if (rd.y < -0.04 && vc.cam_pos.y < vc.cloud_floor) {
		return;
	}

	// Use coherent midpoint sampling (0.5) instead of per-texel IGN jitter:
	// the sky radiance octmap is not temporally denoised, so high-frequency jitter
	// would bake into static grain on mirror/water reflections.
	float cloud_dist = 0.0;
	vec4 cloud = vc_march_cloud(vc.cam_pos, rd, 200000.0, 0.5, sky_lut, weather_tex, shape_tex, detail_tex, height_profile_1_tex, height_profile_2_tex, transmittance_lut, cloud_dist);

	if (vc.cam_pos.y < vc.cloud_floor) {
		float horizon_fade = smoothstep(-0.01, 0.05, rd.y);
		cloud.rgb *= horizon_fade;
		cloud.a = mix(1.0, cloud.a, horizon_fade);
	}

	if (cloud.a >= 0.999) {
		return;
	}

	vec4 sky_col = imageLoad(sky_octmap_io, px);
	sky_col.rgb = sky_col.rgb * cloud.a + cloud.rgb * so.exposure_scale;
	imageStore(sky_octmap_io, px, sky_col);
}
