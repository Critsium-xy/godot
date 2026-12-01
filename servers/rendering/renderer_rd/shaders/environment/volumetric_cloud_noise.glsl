#[compute]

#version 450

#VERSION_DEFINES

// One-time GPU procedural generator for tileable 3D/2D volumetric cloud noise textures.
// Modes:
//   MODE_SHAPE_3D      : 128^3 RGBA8 (R = Perlin-Worley FBM, G/B/A = 3 Worley FBM octaves)
//   MODE_DETAIL_3D     : 32^3  RGBA8 (R/G/B = high-freq Worley octaves, A = curl scalar)
//   MODE_WEATHER_2D    : 512^2 RGBA8 (R = coverage macro, G = cloud type, B/A = smooth macro domain warp XZ)
//   MODE_DOWNSAMPLE_3D : 2x2x2 box-filter mipmap downsample for 3D shape noise

#if defined(MODE_SHAPE_3D) || defined(MODE_DETAIL_3D)
layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;
layout(rgba8, set = 0, binding = 0) uniform restrict writeonly image3D out_tex_3d;
#elif defined(MODE_DOWNSAMPLE_3D)
layout(local_size_x = 4, local_size_y = 4, local_size_z = 4) in;
layout(set = 0, binding = 0) uniform sampler3D src_tex_3d;
layout(rgba8, set = 0, binding = 1) uniform restrict writeonly image3D out_tex_3d;
#else
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
layout(rgba8, set = 0, binding = 0) uniform restrict writeonly image2D out_tex_2d;
#endif

layout(push_constant, std430) uniform Params {
	int size;
	int pad0;
	int pad1;
	int pad2;
}
params;

vec3 hash33(vec3 p) {
	p = fract(p * vec3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yxz + 33.33);
	return fract((p.xxy + p.yxx) * p.zyx);
}

// Tileable 3D gradient noise in [0, 1].
float tileable_perlin(vec3 uvw, float freq) {
	vec3 p = uvw * freq;
	vec3 i = floor(p);
	vec3 f = fract(p);
	vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);

	float n000 = dot(hash33(mod(i + vec3(0, 0, 0), freq)) * 2.0 - 1.0, f - vec3(0, 0, 0));
	float n100 = dot(hash33(mod(i + vec3(1, 0, 0), freq)) * 2.0 - 1.0, f - vec3(1, 0, 0));
	float n010 = dot(hash33(mod(i + vec3(0, 1, 0), freq)) * 2.0 - 1.0, f - vec3(0, 1, 0));
	float n110 = dot(hash33(mod(i + vec3(1, 1, 0), freq)) * 2.0 - 1.0, f - vec3(1, 1, 0));
	float n001 = dot(hash33(mod(i + vec3(0, 0, 1), freq)) * 2.0 - 1.0, f - vec3(0, 0, 1));
	float n101 = dot(hash33(mod(i + vec3(1, 0, 1), freq)) * 2.0 - 1.0, f - vec3(1, 0, 1));
	float n011 = dot(hash33(mod(i + vec3(0, 1, 1), freq)) * 2.0 - 1.0, f - vec3(0, 1, 1));
	float n111 = dot(hash33(mod(i + vec3(1, 1, 1), freq)) * 2.0 - 1.0, f - vec3(1, 1, 1));

	float nx00 = mix(n000, n100, u.x);
	float nx10 = mix(n010, n110, u.x);
	float nx01 = mix(n001, n101, u.x);
	float nx11 = mix(n011, n111, u.x);
	float nxy0 = mix(nx00, nx10, u.y);
	float nxy1 = mix(nx01, nx11, u.y);
	return clamp(mix(nxy0, nxy1, u.z) * 0.5 + 0.5, 0.0, 1.0);
}

// Tileable 3D inverted Worley cellular noise in [0, 1] (1 at cell centers, 0 at edges).
float tileable_worley(vec3 uvw, float freq) {
	vec3 p = uvw * freq;
	vec3 id = floor(p);
	vec3 f = fract(p);

	float min_d = 10.0;
	for (int z = -1; z <= 1; ++z) {
		for (int y = -1; y <= 1; ++y) {
			for (int x = -1; x <= 1; ++x) {
				vec3 offset = vec3(float(x), float(y), float(z));
				vec3 cell = mod(id + offset, freq);
				vec3 rnd = hash33(cell);
				vec3 diff = offset + rnd - f;
				min_d = min(min_d, dot(diff, diff));
			}
		}
	}
	return 1.0 - clamp(sqrt(min_d), 0.0, 1.0);
}

float perlin_fbm(vec3 uvw, float base_freq, int octaves) {
	float sum = 0.0;
	float amp = 0.5;
	float norm = 0.0;
	float f = base_freq;
	for (int i = 0; i < octaves; ++i) {
		sum += tileable_perlin(uvw, f) * amp;
		norm += amp;
		f *= 2.0;
		amp *= 0.5;
	}
	return sum / norm;
}

float worley_fbm(vec3 uvw, float freq) {
	return tileable_worley(uvw, freq) * 0.625 +
			tileable_worley(uvw, freq * 2.0) * 0.25 +
			tileable_worley(uvw, freq * 4.0) * 0.125;
}

void main() {
#if defined(MODE_SHAPE_3D)
	ivec3 pos = ivec3(gl_GlobalInvocationID.xyz);
	if (any(greaterThanEqual(pos, ivec3(params.size)))) {
		return;
	}
	vec3 uvw = (vec3(pos) + 0.5) / float(params.size);

	float pfbm = perlin_fbm(uvw, 4.0, 5);
	float w0 = worley_fbm(uvw, 4.0);
	float w1 = worley_fbm(uvw, 8.0);
	float w2 = worley_fbm(uvw, 16.0);

	// Remap Perlin by Worley (Nubis Perlin-Worley).
	float pw = clamp((pfbm - (1.0 - w0) * 0.5) / max(1.0 - (1.0 - w0) * 0.5, 1e-4), 0.0, 1.0);
	imageStore(out_tex_3d, pos, vec4(pw, w0, w1, w2));

#elif defined(MODE_DETAIL_3D)
	ivec3 pos = ivec3(gl_GlobalInvocationID.xyz);
	if (any(greaterThanEqual(pos, ivec3(params.size)))) {
		return;
	}
	vec3 uvw = (vec3(pos) + 0.5) / float(params.size);

	float w0 = worley_fbm(uvw, 4.0);
	float w1 = worley_fbm(uvw, 8.0);
	float w2 = worley_fbm(uvw, 16.0);
	float curl = perlin_fbm(uvw + vec3(0.37, 0.19, 0.71), 4.0, 3);
	imageStore(out_tex_3d, pos, vec4(w0, w1, w2, curl));

#elif defined(MODE_DOWNSAMPLE_3D)
	ivec3 pos = ivec3(gl_GlobalInvocationID.xyz);
	if (any(greaterThanEqual(pos, ivec3(params.size)))) {
		return;
	}
	// Single trilinear fetch at the exact center of the 2x2x2 source voxel block performs an exact 8-tap box filter.
	vec3 uvw = (vec3(pos) + 0.5) / float(params.size);
	imageStore(out_tex_3d, pos, textureLod(src_tex_3d, uvw, 0.0));

#else
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	if (any(greaterThanEqual(pos, ivec2(params.size)))) {
		return;
	}
	vec2 uv = (vec2(pos) + 0.5) / float(params.size);

	float cov = perlin_fbm(vec3(uv, 0.15), 3.0, 4);
	cov = smoothstep(0.22, 0.78, cov);
	float ctype = perlin_fbm(vec3(uv.yx + vec2(0.41, 0.73), 0.65), 2.0, 3);
	float warp_x = perlin_fbm(vec3(uv + vec2(0.19, 0.53), 0.35), 2.0, 3);
	float warp_z = perlin_fbm(vec3(uv.yx + vec2(0.73, 0.29), 0.85), 2.0, 3);
	imageStore(out_tex_2d, pos, vec4(cov, ctype, warp_x, warp_z));
#endif
}
