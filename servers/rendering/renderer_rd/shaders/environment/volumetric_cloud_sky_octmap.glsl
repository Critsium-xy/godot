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
	float _pad0;
	float _pad1;
	float _pad2;
}
so;

vec2 vc_dir_to_oct_local(vec3 d) {
	d /= (abs(d.x) + abs(d.y) + abs(d.z));
	vec2 o = d.z >= 0.0 ? d.xy : (1.0 - abs(d.yx)) * vec2(d.x >= 0.0 ? 1.0 : -1.0, d.y >= 0.0 ? 1.0 : -1.0);
	return o * 0.5 + 0.5;
}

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

	vec2 uv = (vec2(px) + 0.5) / vec2(so.map_size);
	vec3 rd = oct_to_vec3_with_border(uv, so.border_size_y);

	vec2 cloud_uv = vc_dir_to_oct_local(rd);
	vec2 filter_offset = vec2(0.75) / vec2(textureSize(refl_cloud_from_tex, 0));
	vec4 c_from = vc_sample_refl_filtered(refl_cloud_from_tex, cloud_uv, filter_offset);
	vec4 c_to = vc_sample_refl_filtered(refl_cloud_to_tex, cloud_uv, filter_offset);
	vec4 cloud = mix(c_from, c_to, clamp(so.blend, 0.0, 1.0));
	if (cloud.a >= 0.999) {
		return;
	}

	vec4 sky_col = imageLoad(sky_octmap_io, px);
	sky_col.rgb = sky_col.rgb * cloud.a + cloud.rgb * so.exposure_scale;
	imageStore(sky_octmap_io, px, sky_col);
}
