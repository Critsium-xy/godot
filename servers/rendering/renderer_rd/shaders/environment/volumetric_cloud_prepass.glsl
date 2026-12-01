#[compute]

#version 450

#VERSION_DEFINES

#include "volumetric_cloud_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 1) uniform sampler2D full_depth_tex;
layout(r32f, set = 0, binding = 2) uniform restrict writeonly image2D low_depth_out;

// Conservative furthest-depth downsample (minimum reverse-Z across each low-res pixel's full-res footprint).
// Stores linear scene distance (meters) directly so Raymarch & Checkerboard Temporal avoid redundant inv_projection math
// and never truncate clouds behind foreground object silhouettes.
void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(px, vc.render_size))) {
		return;
	}

	ivec2 p0 = (px * vc.full_size) / max(vc.render_size, ivec2(1));
	ivec2 p1 = ((px + ivec2(1)) * vc.full_size + vc.render_size - ivec2(1)) / max(vc.render_size, ivec2(1));
	p0 = clamp(p0, ivec2(0), vc.full_size - ivec2(1));
	p1 = clamp(p1, p0 + ivec2(1), min(p0 + ivec2(12), vc.full_size));

	float furthest_z = 1.0;
	for (int y = p0.y; y < p1.y; ++y) {
		for (int x = p0.x; x < p1.x; ++x) {
			furthest_z = min(furthest_z, texelFetch(full_depth_tex, ivec2(x, y), 0).r);
		}
	}

	float scene_dist = 200000.0;
	if (furthest_z > 1e-6) {
		vec2 uv = (vec2(px) + 0.5) / vec2(vc.render_size);
		vec2 ndc = uv * 2.0 - 1.0;
		vec4 view_p = vc.inv_projection * vec4(ndc, furthest_z, 1.0);
		view_p.xyz /= view_p.w;
		scene_dist = length(view_p.xyz);
	}

	imageStore(low_depth_out, px, vec4(scene_dist, 0.0, 0.0, 0.0));
}
