#[compute]

#version 450

#VERSION_DEFINES

#include "volumetric_cloud_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 1) uniform image2D scene_color_io;
layout(set = 0, binding = 2) uniform sampler2D full_depth_tex;
#ifdef MODE_SKY_BAKED
layout(set = 0, binding = 3) uniform sampler2D sky_baked_from_tex;
layout(set = 0, binding = 4) uniform sampler2D sky_baked_to_tex;
#else
layout(set = 0, binding = 3) uniform sampler2D cloud_color_tex;
layout(set = 0, binding = 4) uniform sampler2D cloud_depth_tex;
#endif

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(px, vc.full_size))) {
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / vec2(vc.full_size);
	float full_z = texelFetch(full_depth_tex, px, 0).r;

#ifdef MODE_SKY_BAKED
	// Sky-Baked mode: ultra-low-cost, zero-noise octahedral clouds composited on sky pixels.
	if (full_z > 1e-6) {
		return;
	}

	vec2 ndc = uv * 2.0 - 1.0;
	vec4 view_far = vc.inv_projection * vec4(ndc, 0.0, 1.0);
	view_far.xyz /= view_far.w;
	vec3 rd = normalize(mat3(vc.cam_transform) * normalize(view_far.xyz));

	vec2 oct_uv = vc_dir_to_oct(rd);
	vec4 c_from = textureLod(sky_baked_from_tex, oct_uv, 0.0);
	vec4 c_to = textureLod(sky_baked_to_tex, oct_uv, 0.0);
	vec4 cloud = mix(c_from, c_to, clamp(vc.sky_baked_blend, 0.0, 1.0));

	if (cloud.a >= 0.999) {
		return;
	}

	vec4 scene = imageLoad(scene_color_io, px);
	scene.rgb = scene.rgb * cloud.a + cloud.rgb;
	imageStore(scene_color_io, px, scene);

#else
	// Volumetric mode: depth-aware bilateral upsample + gentle transmittance-aware spatial denoise.
	vec2 ndc = uv * 2.0 - 1.0;
	float full_dist = 200000.0;
	if (full_z > 1e-6) {
		vec4 view_p = vc.inv_projection * vec4(ndc, full_z, 1.0);
		view_p.xyz /= view_p.w;
		full_dist = length(view_p.xyz);
	}

	vec2 low_coord = uv * vec2(vc.render_size) - 0.5;
	ivec2 base_px = ivec2(floor(low_coord));
	vec2 frac_uv = clamp(low_coord - vec2(base_px), vec2(0.0), vec2(1.0));

	// Depth-aware 2x2 bilateral upsampling prevents halos around mountain/building silhouettes.
	const ivec2 OFF2[4] = ivec2[](ivec2(0, 0), ivec2(1, 0), ivec2(0, 1), ivec2(1, 1));
	float bil_w[4] = float[](
			(1.0 - frac_uv.x) * (1.0 - frac_uv.y),
			frac_uv.x * (1.0 - frac_uv.y),
			(1.0 - frac_uv.x) * frac_uv.y,
			frac_uv.x * frac_uv.y);

	vec4 accum = vec4(0.0);
	float wsum = 0.0;
	bool full_is_sky = full_dist > 150000.0;

	for (int k = 0; k < 4; ++k) {
		ivec2 lp = clamp(base_px + OFF2[k], ivec2(0), vc.render_size - ivec2(1));
		vec4 c = texelFetch(cloud_color_tex, lp, 0);
		float low_scene_dist = texelFetch(cloud_depth_tex, lp, 0).g;
		bool low_is_sky = low_scene_dist > 150000.0;

		float depth_w = 1.0;
		if (full_is_sky != low_is_sky) {
			depth_w = 0.02;
		} else if (!full_is_sky) {
			float rel_err = abs(full_dist - low_scene_dist) / max(min(full_dist, low_scene_dist), 5.0);
			depth_w = exp(-rel_err * 12.0);
		}

		float w = bil_w[k] * depth_w;
		accum += c * w;
		wsum += w;
	}

	vec4 cloud = (wsum > 1e-5) ? (accum / wsum) : textureLod(cloud_color_tex, uv, 0.0);

	// Optional gentle depth-aware cross filter (uses depth + transmittance, avoiding noisy-luma self-lock).
	if (vc.spatial_denoise_strength > 0.001) {
		const ivec2 CROSS[4] = ivec2[](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));
		ivec2 center_lp = clamp(ivec2(uv * vec2(vc.render_size)), ivec2(0), vc.render_size - ivec2(1));
		vec4 smooth_c = cloud;
		float smooth_w = 1.0;
		for (int k = 0; k < 4; ++k) {
			ivec2 np = clamp(center_lp + CROSS[k], ivec2(0), vc.render_size - ivec2(1));
			vec4 nc = texelFetch(cloud_color_tex, np, 0);
			float n_scene_dist = texelFetch(cloud_depth_tex, np, 0).g;
			bool n_is_sky = n_scene_dist > 150000.0;
			if (n_is_sky != full_is_sky) {
				continue;
			}
			float dw = full_is_sky ? 1.0 : exp(-abs(full_dist - n_scene_dist) / max(full_dist * 0.08, 5.0));
			float tw = exp(-abs(nc.a - cloud.a) * 3.0);
			float w = 0.35 * dw * tw;
			smooth_c += nc * w;
			smooth_w += w;
		}
		cloud = mix(cloud, smooth_c / smooth_w, clamp(vc.spatial_denoise_strength, 0.0, 1.0) * 0.65);
	}

	if (cloud.a >= 0.999) {
		return;
	}

	vec4 scene = imageLoad(scene_color_io, px);
	scene.rgb = scene.rgb * cloud.a + cloud.rgb;
	imageStore(scene_color_io, px, scene);
#endif
}
