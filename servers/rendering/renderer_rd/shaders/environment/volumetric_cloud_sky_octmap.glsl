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

void main() {
	ivec2 px = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(px, so.map_size))) {
		return;
	}

	vec2 uv = (vec2(px) + 0.5) / vec2(so.map_size);
	vec3 rd = oct_to_vec3_with_border(uv, so.border_size_y);

	vec2 cloud_uv = vc_dir_to_oct_local(rd);
	vec4 c_from = textureLod(refl_cloud_from_tex, cloud_uv, 0.0);
	vec4 c_to = textureLod(refl_cloud_to_tex, cloud_uv, 0.0);
	vec4 cloud = mix(c_from, c_to, clamp(so.blend, 0.0, 1.0));
	if (cloud.a >= 0.999) {
		return;
	}

	vec4 sky_col = imageLoad(sky_octmap_io, px);
	sky_col.rgb = sky_col.rgb * cloud.a + cloud.rgb * so.exposure_scale;
	imageStore(sky_octmap_io, px, sky_col);
}
