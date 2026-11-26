#[compute]

#version 450

#VERSION_DEFINES

#include "volumetric_cloud_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 1) uniform restrict writeonly image2D sky_baked_out;
layout(set = 0, binding = 2) uniform sampler2D sky_lut;
layout(set = 0, binding = 3) uniform sampler2D weather_tex;
layout(set = 0, binding = 4) uniform sampler3D shape_tex;
layout(set = 0, binding = 5) uniform sampler3D detail_tex;
layout(set = 0, binding = 6) uniform sampler2D height_profile_1_tex;
layout(set = 0, binding = 7) uniform sampler2D height_profile_2_tex;
layout(set = 0, binding = 8) uniform sampler2D transmittance_lut;

void main() {
	ivec2 local_px = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(local_px, vc.tile_size))) {
		return;
	}

	ivec2 px = vc.tile_offset + local_px;
	if (any(greaterThanEqual(px, vc.sky_baked_size))) {
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / vec2(vc.sky_baked_size);
	vec3 rd = vc_oct_to_dir(uv);

	// Skip below-horizon texels when camera is below the cloud deck.
	if (rd.y < -0.05 && vc.cam_pos.y < vc.cloud_floor) {
		imageStore(sky_baked_out, px, vec4(0.0, 0.0, 0.0, 1.0));
		return;
	}

	// Use coherent midpoint (0.5) for low-res reflection cache (<=256) so mirror/water reflections
	// have zero static grain; use deterministic IGN jitter for full-res Sky-Baked clouds.
	float jitter = (vc.sky_baked_size.x <= 256) ? 0.5 : fract(52.9829189 * fract(dot(vec2(px), vec2(0.06711056, 0.00583715))));
	float cloud_dist = 0.0;
	vec4 cloud = vc_march_cloud(vc.cam_pos, rd, 200000.0, jitter, sky_lut, weather_tex, shape_tex, detail_tex, height_profile_1_tex, height_profile_2_tex, transmittance_lut, cloud_dist);

	// Smoothly fade near-horizon tangent rays to prevent octahedral stretching streaks.
	float horizon_fade = smoothstep(-0.01, 0.05, rd.y);
	if (vc.cam_pos.y < vc.cloud_floor) {
		cloud.rgb *= horizon_fade;
		cloud.a = mix(1.0, cloud.a, horizon_fade);
	}

	imageStore(sky_baked_out, px, cloud);
}
