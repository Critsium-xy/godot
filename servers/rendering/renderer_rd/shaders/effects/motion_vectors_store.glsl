#[compute]

#version 450

#VERSION_DEFINES

#include "motion_vector_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(set = 0, binding = 0) uniform sampler2D depth_buffer;
layout(rg16f, set = 0, binding = 1) uniform restrict writeonly image2D velocity_buffer;

#ifdef DECODE_VELOCITY
layout(set = 0, binding = 2) uniform sampler2D source_velocity;
#endif

#ifdef WRITE_SPECULAR_MASK
layout(rgba8, set = 0, binding = 3) uniform restrict writeonly image2D specular_mask_buffer;
layout(set = 0, binding = 4) uniform sampler2D scene_color;
layout(set = 0, binding = 5) uniform sampler2D normal_roughness_tex;
layout(set = 0, binding = 6) uniform sampler2D separate_specular_tex;
layout(set = 0, binding = 7) uniform sampler2D hit_dist_tex;
#endif

layout(push_constant, std430) uniform Params {
	highp mat4 reprojection_matrix;
	vec2 resolution;
	uint flags;
	float z_near;
	float z_far;
	float pad0;
	float pad1;
	float pad2;
}
params;

#ifdef WRITE_SPECULAR_MASK
float safe_luma(vec3 c) {
	if (any(isnan(c)) || any(isinf(c))) {
		return 0.0;
	}
	return max(0.0, dot(c, vec3(0.2126, 0.7152, 0.0722)));
}

vec4 decode_normal_roughness(ivec2 p) {
	vec4 nr = texelFetch(normal_roughness_tex, p, 0);
	vec3 n = nr.xyz * 2.0 - 1.0;
	float len2 = dot(n, n);
	n = len2 > 1e-6 ? n * inversesqrt(len2) : vec3(0.0, 0.0, 1.0);
	float r = nr.w;
	if (r > 0.5) {
		r = 1.0 - r;
	}
	r = clamp(r / (127.0 / 255.0), 0.0, 1.0);
	return vec4(n, r);
}

float linearize_reversed_z(float d) {
	float nf = params.z_near / params.z_far;
	return params.z_near / max(1e-7, mix(nf, 1.0, clamp(d, 0.0, 1.0)));
}

float encode_reversed_z(float lin_z) {
	float nf = params.z_near / params.z_far;
	return clamp((params.z_near / max(params.z_near, lin_z) - nf) / max(1e-6, 1.0 - nf), 1e-6, 1.0);
}

float pack_delta_mv(float dv_px) {
	// Exact zero at 127/255, range [-8.0, +8.0] input pixels.
	float q = round(clamp(dv_px * (127.0 / 8.0), -127.0, 127.0)) + 127.0;
	return q / 255.0;
}

vec4 compute_specular_and_thin_features(ivec2 pos, vec2 uv, float depth_c, vec2 surf_vel_uv) {
	vec2 zero_mv = vec2(127.0 / 255.0);
	if (depth_c <= 0.0) {
		return vec4(0.0, zero_mv, 0.0);
	}
	ivec2 limit = ivec2(params.resolution) - 1;
	bool ortho = (params.flags & 8u) != 0u;
	float z_c = ortho ? mix(params.z_far, params.z_near, clamp(depth_c, 0.0, 1.0)) : linearize_reversed_z(depth_c);

	const ivec2 offsets[4] = ivec2[4](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));
	float y_c = safe_luma(texelFetch(scene_color, pos, 0).rgb);
	float y_sum = 0.0;
	float w_sum = 0.0;
	float z_neighbors[4];
	int deeper_count = 0;
	for (int i = 0; i < 4; i++) {
		ivec2 q = clamp(pos + offsets[i], ivec2(0), limit);
		float d_q = texelFetch(depth_buffer, q, 0).x;
		float z_q = d_q <= 0.0 ? params.z_far : (ortho ? mix(params.z_far, params.z_near, clamp(d_q, 0.0, 1.0)) : linearize_reversed_z(d_q));
		z_neighbors[i] = z_q;
		if (z_q > z_c * 1.035) {
			deeper_count++;
		}
		float same_surface = 1.0 - smoothstep(0.02 * z_c, 0.08 * z_c, abs(z_q - z_c));
		float y_q = safe_luma(texelFetch(scene_color, q, 0).rgb);
		y_sum += y_q * same_surface;
		w_sum += same_surface;
	}
	// Subpixel thin wire / ridge detector: closer than opposing neighbor pairs simultaneously.
	bool thin_h = z_neighbors[0] > z_c * 1.03 && z_neighbors[1] > z_c * 1.03;
	bool thin_v = z_neighbors[2] > z_c * 1.03 && z_neighbors[3] > z_c * 1.03;
	float thin_hint = (thin_h || thin_v) ? 1.0 : (deeper_count >= 3 ? 0.65 : 0.0);

	float spec_ratio = 0.0;
	float roughness = 0.35;
	float curv = 0.12;
	bool has_nr = (params.flags & 1u) != 0u;
	if (has_nr) {
		vec4 nr_c = decode_normal_roughness(pos);
		roughness = nr_c.w;
		if (w_sum > 0.5) {
			float c_acc = 0.0;
			for (int i = 0; i < 4; i++) {
				ivec2 q = clamp(pos + offsets[i], ivec2(0), limit);
				float same_surface = 1.0 - smoothstep(0.02 * z_c, 0.08 * z_c, abs(z_neighbors[i] - z_c));
				c_acc += length(nr_c.xyz - decode_normal_roughness(q).xyz) * same_surface;
			}
			curv = c_acc / w_sum;
		}
	}

	float smooth_w = 1.0 - smoothstep(0.22, 0.55, roughness);
	if ((params.flags & 2u) != 0u) {
		// Direct physical specular ratio from Forward+ separate specular buffer.
		float y_spec = safe_luma(texelFetch(separate_specular_tex, pos, 0).rgb);
		spec_ratio = clamp(y_spec / max(0.04, y_c + y_spec * 0.25), 0.0, 1.0) * (has_nr ? max(0.25, smooth_w) : 1.0);
	} else if (y_c >= 0.25 && w_sum >= 1.2) {
		float y_avg = y_sum / w_sum;
		float spike = max(0.0, y_c - y_avg) / (0.18 + y_avg);
		float spike_factor = smoothstep(0.15, 1.30, spike) * smoothstep(0.28, 1.25, y_c);
		if (has_nr) {
			float curv_w = smoothstep(0.02, 0.24, curv);
			spec_ratio = clamp(spike_factor * smooth_w * (0.25 + 0.75 * curv_w) * 0.90, 0.0, 0.90);
		} else {
			float hdr_w = smoothstep(1.08, 2.60, y_c);
			spec_ratio = clamp(spike_factor * hdr_w * 0.75, 0.0, 0.75);
		}
	}

	vec2 encoded_dmv = zero_mv;
	if (!ortho && spec_ratio > 0.04 && smooth_w > 0.05) {
		float ray_dist = -1.0;
		if ((params.flags & 4u) != 0u) {
			ray_dist = textureLod(hit_dist_tex, uv, 0.0).r;
		}
		if (ray_dist <= 0.0) {
			// Curved-mirror virtual image focal distance for distant/sky lights.
			ray_dist = z_c * (1.0 - roughness) / max(0.025, 3.2 * curv);
		}
		float z_virt = clamp(z_c + ray_dist * (1.0 - roughness * 0.8), z_c, params.z_far);
		float d_virt = min(depth_c, encode_reversed_z(z_virt));
		vec2 virt_vel_uv = derive_motion_vector(uv, d_virt, params.reprojection_matrix);
		vec2 dmv_px = (virt_vel_uv - surf_vel_uv) * params.resolution;
		if (!any(isnan(dmv_px)) && !any(isinf(dmv_px))) {
			encoded_dmv = vec2(pack_delta_mv(dmv_px.x), pack_delta_mv(dmv_px.y));
		}
	}

	return vec4(spec_ratio, encoded_dmv, thin_hint);
}
#endif

void main() {
	// Out of bounds check.
	if (any(greaterThanEqual(vec2(gl_GlobalInvocationID.xy), params.resolution))) {
		return;
	}

	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	float depth = texelFetch(depth_buffer, pos, 0).x;
	vec2 uv = (vec2(pos) + 0.5f) / params.resolution;
	vec2 cam_velocity = derive_motion_vector(uv, depth, params.reprojection_matrix);

	vec2 final_velocity = cam_velocity;
#ifdef DECODE_VELOCITY
	vec2 source = texelFetch(source_velocity, pos, 0).xy;
	if (!all(lessThanEqual(source, vec2(-1.0)))) {
		final_velocity = source;
	}
#endif
	imageStore(velocity_buffer, pos, vec4(final_velocity, 0.0f, 0.0f));

#ifdef WRITE_SPECULAR_MASK
	vec4 comp = compute_specular_and_thin_features(pos, uv, depth, cam_velocity);
	imageStore(specular_mask_buffer, pos, comp);
#endif
}
