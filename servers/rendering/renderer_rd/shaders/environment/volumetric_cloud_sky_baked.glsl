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

// Non-periodic 2D hash (no diagonal lattice artifacts under octahedral magnification).
float vc_hash12(vec2 p) {
	vec3 p3 = fract(vec3(p.xyx) * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.x + p3.y) * p3.z);
}

void main() {
	// 8x8 micro-tile striding: each compute workgroup writes a coherent 8x8 pixel block
	// while striding uniformly across the octahedral sky so horizon-band rays are evenly
	// distributed across every frame (eliminating single-frame horizon tile spikes).
	ivec2 stride = max(vc.sky_baked_tile_stride, ivec2(1));
	ivec2 block_coord = ivec2(gl_WorkGroupID.xy) * stride + vc.tile_offset;
	ivec2 px = block_coord * 8 + ivec2(gl_LocalInvocationID.xy);
	if (any(greaterThanEqual(px, vc.sky_baked_size))) {
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / vec2(vc.sky_baked_size);
	vec3 rd = vc_oct_to_dir(uv);

	// Skip below-horizon texels where horizon_fade == 0.0 when camera is below the cloud deck.
	if (rd.y <= -0.01 && vc.cam_pos.y < vc.cloud_floor) {
		imageStore(sky_baked_out, px, vec4(0.0, 0.0, 0.0, 1.0));
		return;
	}

	// Use coherent midpoint (0.5) for low-res reflection cache (<=256); for full-res Sky-Baked
	// (3x finer steps + 4-tap cubic B-spline upsample, no TAA), keep shadow-march coherent (jitter_lighting=false)
	// so multi-kilometer shadow probes never mottle, and apply only gentle view-step jitter (±15%) to break up rings.
	float jitter = (vc.sky_baked_size.x <= 256) ? 0.5 : mix(0.5, vc_hash12(vec2(px)), 0.30);
	float cloud_dist = 0.0;
	vec4 cloud = vc_march_cloud(vc.cam_pos, rd, 200000.0, jitter, false, sky_lut, weather_tex, shape_tex, detail_tex, height_profile_1_tex, height_profile_2_tex, transmittance_lut, cloud_dist);

	// Smoothly fade near-horizon tangent rays to prevent octahedral stretching streaks.
	float horizon_fade = smoothstep(-0.01, 0.05, rd.y);
	if (vc.cam_pos.y < vc.cloud_floor) {
		cloud.rgb *= horizon_fade;
		cloud.a = mix(1.0, cloud.a, horizon_fade);
	}

	imageStore(sky_baked_out, px, cloud);
}
