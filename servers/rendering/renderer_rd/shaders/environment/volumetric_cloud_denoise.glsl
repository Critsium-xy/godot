#[compute]

#version 450

#VERSION_DEFINES

#include "volumetric_cloud_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 1) uniform sampler2D resolved_color_tex;
layout(set = 0, binding = 2) uniform sampler2D resolved_depth_tex;
layout(rgba16f, set = 0, binding = 3) uniform restrict writeonly image2D denoised_color_out;

// Render-resolution edge-aware bilateral denoise pass.
// Runs once per low-res texel (4x-64x fewer invocations than full-res composite) while preserving
// geometry silhouettes, cloud transmittance edges, and sunlit-to-shadow terminators.
void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(px, vc.render_size))) {
		return;
	}

	vec4 center = texelFetch(resolved_color_tex, px, 0);
	float strength = clamp(vc.spatial_denoise_strength, 0.0, 1.0);
	if (strength <= 0.001) {
		imageStore(denoised_color_out, px, center);
		return;
	}

	float c_scene_dist = texelFetch(resolved_depth_tex, px, 0).g;
	bool c_is_sky = c_scene_dist > VC_SKY_DIST_THRESHOLD;
	float c_luma = dot(max(center.rgb, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));

	vec4 sum = center;
	float wsum = 1.0;

	for (int dy = -1; dy <= 1; ++dy) {
		for (int dx = -1; dx <= 1; ++dx) {
			if (dx == 0 && dy == 0) {
				continue;
			}
			ivec2 np = clamp(px + ivec2(dx, dy), ivec2(0), vc.render_size - ivec2(1));
			float n_scene_dist = texelFetch(resolved_depth_tex, np, 0).g;
			bool n_is_sky = n_scene_dist > VC_SKY_DIST_THRESHOLD;
			if (n_is_sky != c_is_sky) {
				continue;
			}

			vec4 nc = texelFetch(resolved_color_tex, np, 0);
			float spatial_w = 1.0 / (1.0 + float(dx * dx + dy * dy));
			float depth_w = c_is_sky ? 1.0 : exp(-abs(c_scene_dist - n_scene_dist) / max(c_scene_dist * 0.08, 5.0));
			float trans_w = exp(-abs(nc.a - center.a) * 3.0);
			float n_luma = dot(max(nc.rgb, vec3(0.0)), vec3(0.2126, 0.7152, 0.0722));
			float luma_w = exp(-abs(n_luma - c_luma) / (c_luma * 0.65 + 0.08));

			float w = spatial_w * depth_w * trans_w * luma_w;
			sum += nc * w;
			wsum += w;
		}
	}

	vec4 filtered = sum / max(wsum, 1e-5);
	imageStore(denoised_color_out, px, mix(center, filtered, strength * 0.75));
}
