#[compute]

#version 450

#VERSION_DEFINES

#include "../oct_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 0) uniform image2D sky_octmap_io;
layout(set = 0, binding = 1) uniform sampler2D refl_cloud_from_tex;
layout(set = 0, binding = 2) uniform sampler2D refl_cloud_to_tex;

layout(push_constant, std430) uniform SkyOctmapPushConstant {
	ivec2 map_size;
	float border_size_y; // 1.0 - uv_border_size * 2.0
	float exposure_scale; // luminance_multiplier * brightness_multiplier
	float blend; // smooth cross-fade [0..1] between from & to snapshots
	float cloud_affect; // [0..1] blend strength of clouds onto sky octmap
	float hdr_limit_ratio; // >0 enables hue-preserving soft-knee HDR cap relative to sky luminance (for diffuse IBL)
	float _pad0;
	vec4 sky_orient_row0; // Environment sky_orientation (sky-local -> world)
	vec4 sky_orient_row1;
	vec4 sky_orient_row2;
}
so;

vec4 vc_sample_refl_filtered(sampler2D tex, vec2 uv, vec2 half_px) {
	// 4-tap bilinear Kawase/tent prefilter (~3x3 footprint) suppresses motion shimmering at near-zero cost.
	vec2 o0 = clamp(uv + vec2(-half_px.x, -half_px.y), vec2(0.002), vec2(0.998));
	vec2 o1 = clamp(uv + vec2(half_px.x, -half_px.y), vec2(0.002), vec2(0.998));
	vec2 o2 = clamp(uv + vec2(-half_px.x, half_px.y), vec2(0.002), vec2(0.998));
	vec2 o3 = clamp(uv + vec2(half_px.x, half_px.y), vec2(0.002), vec2(0.998));
	return 0.25 * (textureLod(tex, o0, 0.0) + textureLod(tex, o1, 0.0) + textureLod(tex, o2, 0.0) + textureLod(tex, o3, 0.0));
}

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(px, so.map_size))) {
		return;
	}

	float affect = clamp(so.cloud_affect, 0.0, 1.0);
	if (affect <= 0.0005) {
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / vec2(so.map_size);
	vec3 sky_rd = oct_to_vec3_with_border(uv, so.border_size_y);
	// Rotate sky-local direction into world space so Environment.sky_rotation aligns IBL clouds with world clouds.
	vec3 world_rd = normalize(vec3(
			dot(so.sky_orient_row0.xyz, sky_rd),
			dot(so.sky_orient_row1.xyz, sky_rd),
			dot(so.sky_orient_row2.xyz, sky_rd)));

	vec2 cloud_uv = vec3_to_oct(world_rd);
	vec2 filter_offset = vec2(0.75) / vec2(textureSize(refl_cloud_from_tex, 0));
	float b = clamp(so.blend, 0.0, 1.0);
	vec4 cloud;
	if (b <= 0.001) {
		cloud = vc_sample_refl_filtered(refl_cloud_from_tex, cloud_uv, filter_offset);
	} else if (b >= 0.999) {
		cloud = vc_sample_refl_filtered(refl_cloud_to_tex, cloud_uv, filter_offset);
	} else {
		vec4 c_from = vc_sample_refl_filtered(refl_cloud_from_tex, cloud_uv, filter_offset);
		vec4 c_to = vc_sample_refl_filtered(refl_cloud_to_tex, cloud_uv, filter_offset);
		cloud = mix(c_from, c_to, b);
	}
	if (cloud.a >= 0.999) {
		return;
	}

	vec4 sky_col = imageLoad(sky_octmap_io, px);
	vec3 cloud_rgb = cloud.rgb * so.exposure_scale;

	// For diffuse ambient IBL, soft-compress extreme sunlit cloud HDR spikes relative to the underlying
	// sky luminance so bright white silver-linings do not overpower the blue-sky hemisphere integral.
	if (so.hdr_limit_ratio > 0.0) {
		float opacity = max(1.0 - cloud.a, 1e-4);
		float sky_lum = max(dot(sky_col.rgb, vec3(0.2126, 0.7152, 0.0722)), 0.05 * so.exposure_scale);
		float cloud_lum = dot(cloud_rgb, vec3(0.2126, 0.7152, 0.0722));
		float knee = sky_lum * so.hdr_limit_ratio * opacity;
		if (cloud_lum > knee && cloud_lum > 1e-5) {
			float excess = cloud_lum - knee;
			float compressed = knee + excess / (1.0 + excess / max(knee, 1e-4));
			cloud_rgb *= (compressed / cloud_lum);
		}
	}

	vec3 composited = sky_col.rgb * cloud.a + cloud_rgb;
	sky_col.rgb = mix(sky_col.rgb, composited, affect);
	imageStore(sky_octmap_io, px, sky_col);
}
