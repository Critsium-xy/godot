#[vertex]

#version 450

#VERSION_DEFINES

layout(location = 0) out vec2 uv_interp;

void main() {
	vec2 base_arr[3] = vec2[](vec2(-1.0, -1.0), vec2(-1.0, 3.0), vec2(3.0, -1.0));
	gl_Position = vec4(base_arr[gl_VertexIndex], 0.0, 1.0);
	uv_interp = clamp(gl_Position.xy, vec2(0.0, 0.0), vec2(1.0, 1.0)) * 2.0;
}

#[fragment]

#version 450

#VERSION_DEFINES

#define PIXELIZE_FLAG_OUTER_OUTLINE (1u << 0)
#define PIXELIZE_FLAG_INNER_OUTLINE (1u << 1)

layout(location = 0) in vec2 uv_interp;

#ifdef MODE_DEPTH_ONLY

#ifdef USE_LOW_MSAA
layout(set = 0, binding = 0) uniform sampler2DMS low_depth;
#else
layout(set = 0, binding = 0) uniform sampler2D low_depth;
#endif

layout(set = 0, binding = 1, std140) uniform Params {
	mat4 projection;
	mat4 inv_projection;
	vec2 low_size;
	uint flags;
	float outer_depth_bias;
	vec4 outer_tint_darken; // rgb = linear tint, a = darken
	vec4 outer_ink; // rgb = linear ink color, a = ink mix
	vec4 inner_tint_darken; // rgb = linear tint, a = darken
	vec4 inner_params; // x = inner_depth_threshold, y = sample_count
}
params;

#ifdef WRITE_NORMAL_ROUGHNESS
layout(location = 0) out vec4 normal_roughness_out;
#endif

void main() {
	ivec2 low_size = max(ivec2(params.low_size), ivec2(1));
	ivec2 px = clamp(ivec2(floor(uv_interp * vec2(low_size))), ivec2(0), low_size - ivec2(1));

#ifdef USE_LOW_MSAA
	float best_d = 0.0;
	int hit_count = 0;
	int samples = max(int(params.inner_params.y + 0.5), 1);

	for (int s = 0; s < samples; s++) {
		float d = texelFetch(low_depth, px, s).r;
		if (d > 0.0) {
			best_d = max(best_d, d); // Closest sample in Reverse-Z.
			hit_count++;
		}
	}

	if (hit_count * 2 < samples || best_d <= 0.0) {
		discard;
	}
	gl_FragDepth = best_d;
#else
	float d = texelFetch(low_depth, px, 0).r;
	if (d <= 0.0) {
		discard;
	}
	gl_FragDepth = d;
#endif

#ifdef WRITE_NORMAL_ROUGHNESS
	// Camera-facing view-space normal (0, 0, 1) + roughness = 1.0 (dynamic flag set) so
	// SSR/RT reflections skip tracing on pixelized pixels and SVGF/SSIL/DLSS-RR never
	// read stale background normals or mirror roughness = 0.0 over sky.
	normal_roughness_out = vec4(0.5, 0.5, 1.0, 128.0 / 255.0);
#endif
}

#else // !MODE_DEPTH_ONLY

#ifdef USE_LOW_MSAA
layout(set = 0, binding = 0) uniform sampler2DMS low_color;
layout(set = 0, binding = 1) uniform sampler2DMS low_depth;
#else
layout(set = 0, binding = 0) uniform sampler2D low_color;
layout(set = 0, binding = 1) uniform sampler2D low_depth;
#endif

layout(set = 0, binding = 2, std140) uniform Params {
	mat4 projection;
	mat4 inv_projection;
	vec2 low_size;
	uint flags;
	float outer_depth_bias;
	vec4 outer_tint_darken; // rgb = linear tint, a = darken
	vec4 outer_ink; // rgb = linear ink color, a = ink mix
	vec4 inner_tint_darken; // rgb = linear tint, a = darken
	vec4 inner_params; // x = inner_depth_threshold, y = sample_count
}
params;

layout(location = 0) out vec4 frag_color;

void sample_low_texel(ivec2 p_px, out vec4 r_col, out float r_depth) {
#ifdef USE_LOW_MSAA
	vec3 rgb_sum = vec3(0.0);
	float best_d = 0.0;
	int hit_count = 0;
	int samples = max(int(params.inner_params.y + 0.5), 1);

	for (int s = 0; s < samples; s++) {
		vec4 c = texelFetch(low_color, p_px, s);
		float d = texelFetch(low_depth, p_px, s).r;
		if (c.a >= 0.5 && d > 0.0) {
			rgb_sum += c.rgb;
			best_d = max(best_d, d); // Closest sample in Reverse-Z.
			hit_count++;
		}
	}

	if (hit_count > 0) {
		r_col = vec4(rgb_sum / float(hit_count), float(hit_count) / float(samples));
		r_depth = best_d;
	} else {
		r_col = vec4(0.0);
		r_depth = 0.0;
	}
#else
	r_col = texelFetch(low_color, p_px, 0);
	r_depth = texelFetch(low_depth, p_px, 0).r;
#endif
}

float linearize_depth(vec2 p_uv, float p_raw_d) {
	vec4 view = params.inv_projection * vec4(p_uv * 2.0 - 1.0, p_raw_d, 1.0);
	return -view.z / view.w;
}

float bias_depth_closer(vec2 p_uv, float p_raw_d, float p_bias_meters) {
	if (p_bias_meters <= 0.0) {
		return p_raw_d;
	}
	vec4 view = params.inv_projection * vec4(p_uv * 2.0 - 1.0, p_raw_d, 1.0);
	vec3 view_pos = view.xyz / view.w;
	view_pos.z = min(view_pos.z + p_bias_meters, -0.02);
	vec4 clip = params.projection * vec4(view_pos, 1.0);
	return clamp(clip.z / clip.w, 0.0, 1.0);
}

void main() {
	ivec2 low_size = max(ivec2(params.low_size), ivec2(1));
	ivec2 px = clamp(ivec2(floor(uv_interp * vec2(low_size))), ivec2(0), low_size - ivec2(1));

	vec4 center;
	float center_d;
	sample_low_texel(px, center, center_d);

	const ivec2 OFFSETS[4] = ivec2[4](
			ivec2(-1, 0),
			ivec2(1, 0),
			ivec2(0, -1),
			ivec2(0, 1));

	if (center.a < 0.5) {
		if ((params.flags & PIXELIZE_FLAG_OUTER_OUTLINE) == 0u) {
			discard;
		}

		bool found = false;
		float best_d = -1.0;
		vec3 best_col = vec3(0.0);
		ivec2 best_nb = px;

		for (int i = 0; i < 4; i++) {
			ivec2 nb = px + OFFSETS[i];
			if (nb.x < 0 || nb.x >= low_size.x || nb.y < 0 || nb.y >= low_size.y) {
				continue;
			}
			vec4 nb_col;
			float nb_d;
			sample_low_texel(nb, nb_col, nb_d);
			if (nb_col.a >= 0.5 && nb_d > best_d) {
				best_d = nb_d;
				best_col = nb_col.rgb;
				best_nb = nb;
				found = true;
			}
		}

		if (!found || best_d <= 0.0) {
			discard;
		}

		vec3 darkened = best_col * params.outer_tint_darken.a * params.outer_tint_darken.rgb;
		vec3 outline_col = mix(darkened, params.outer_ink.rgb, params.outer_ink.a);

		vec2 nb_uv = (vec2(best_nb) + 0.5) / vec2(low_size);
		gl_FragDepth = bias_depth_closer(nb_uv, best_d, params.outer_depth_bias);
		frag_color = vec4(outline_col, 1.0);
		return;
	}

	if (center_d <= 0.0) {
		discard;
	}

	vec3 out_rgb = center.rgb;
	if ((params.flags & PIXELIZE_FLAG_INNER_OUTLINE) != 0u) {
		vec2 center_uv = (vec2(px) + 0.5) / vec2(low_size);
		float center_z = linearize_depth(center_uv, center_d);
		float max_dz = 0.0;

		for (int i = 0; i < 4; i++) {
			ivec2 nb = px + OFFSETS[i];
			if (nb.x < 0 || nb.x >= low_size.x || nb.y < 0 || nb.y >= low_size.y) {
				continue;
			}
			vec4 nb_col;
			float nb_d;
			sample_low_texel(nb, nb_col, nb_d);
			if (nb_col.a >= 0.5 && nb_d > 0.0) {
				vec2 nb_uv = (vec2(nb) + 0.5) / vec2(low_size);
				float nb_z = linearize_depth(nb_uv, nb_d);
				max_dz = max(max_dz, nb_z - center_z);
			}
		}

		if (max_dz > params.inner_params.x) {
			out_rgb = out_rgb * params.inner_tint_darken.a * params.inner_tint_darken.rgb;
		}
	}

	gl_FragDepth = center_d;
	frag_color = vec4(out_rgb, 1.0);
}

#endif // !MODE_DEPTH_ONLY
