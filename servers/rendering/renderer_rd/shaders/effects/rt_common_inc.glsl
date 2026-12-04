// Shared sampling, ONB, octahedral UV, and attenuation utilities for HWRT compute shaders.

#ifndef RT_PI
#define RT_PI 3.14159265359
#endif
#ifndef M_PI
#define M_PI 3.14159265359
#endif
#ifndef M_TAU
#define M_TAU 6.28318530718
#endif

// Burley (2020) Practical Hash-based Owen-Scrambled 2D Sobol Sampler.
uint pcg_hash(uint v) {
	uint state = v * 747796405u + 2891336453u;
	uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
	return (word >> 22u) ^ word;
}

uint sobol_dim1(uint n) {
	uint r = 0u;
	uint v = 0x80000000u;
	while (n != 0u) {
		if ((n & 1u) != 0u) {
			r ^= v;
		}
		n >>= 1u;
		v ^= v >> 1u;
	}
	return r;
}

uint owen_scramble_burley(uint x, uint seed) {
	x = bitfieldReverse(x);
	x ^= x * 0x3d20adeau;
	x += seed;
	x *= (seed >> 16u) | 1u;
	x ^= x * 0x05526c56u;
	x ^= x * 0x53a22864u;
	return bitfieldReverse(x);
}

vec2 sample_sobol_2d(ivec2 pixel_pos, uint sample_idx, uint total_samples, uint frame) {
	uint p_hash = pcg_hash(uint(pixel_pos.x) ^ pcg_hash(uint(pixel_pos.y) + 0x9e3779b9u));
	uint n = (frame & 4095u) * total_samples + sample_idx;
	uint s0 = bitfieldReverse(n);
	uint s1 = sobol_dim1(n);
	uint x = owen_scramble_burley(s0, pcg_hash(p_hash ^ 0x1b873593u));
	uint y = owen_scramble_burley(s1, pcg_hash(p_hash ^ 0x85ebca6bu));
	return vec2(float(x >> 8u), float(y >> 8u)) * (1.0 / 16777216.0);
}

float ign(vec2 p) {
	return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));
}

vec2 map_square_to_disk_concentric(vec2 u) {
	vec2 offset = 2.0 * u - 1.0;
	if (offset.x == 0.0 && offset.y == 0.0) {
		return vec2(0.0);
	}
	float r;
	float theta;
	if (abs(offset.x) > abs(offset.y)) {
		r = offset.x;
		theta = (RT_PI * 0.25) * (offset.y / offset.x);
	} else {
		r = offset.y;
		theta = (RT_PI * 0.5) - (RT_PI * 0.25) * (offset.x / offset.y);
	}
	return r * vec2(cos(theta), sin(theta));
}

void build_onb(vec3 n, out vec3 tangent, out vec3 bitangent) {
	vec3 up = abs(n.z) < 0.999 ? vec3(0.0, 0.0, 1.0) : vec3(0.0, 1.0, 0.0);
	tangent = normalize(cross(up, n));
	bitangent = cross(n, tangent);
}

vec3 sample_cosine_hemisphere(vec3 n, vec2 u) {
	vec2 disk = map_square_to_disk_concentric(u) * 0.995;
	float z = sqrt(max(1.0 - dot(disk, disk), 0.001));
	vec3 t, b;
	build_onb(n, t, b);
	return normalize(t * disk.x + b * disk.y + n * z);
}

vec2 rt_dir_to_oct_uv(vec3 n, float border) {
	vec3 p = n / max(abs(n.x) + abs(n.y) + abs(n.z), 1e-6);
	vec2 uv = p.xy;
	if (p.z < 0.0) {
		vec2 s = vec2(uv.x >= 0.0 ? 1.0 : -1.0, uv.y >= 0.0 ? 1.0 : -1.0);
		uv = (1.0 - abs(uv.yx)) * s;
	}
	uv = uv * 0.5 + 0.5;
	return uv * (1.0 - border * 2.0) + border;
}

float compute_radial_attenuation(float dist, float inv_range, float decay) {
	float nd = dist * inv_range;
	nd *= nd;
	nd *= nd;
	nd = max(1.0 - nd, 0.0);
	nd *= nd;
	return nd * pow(max(dist, 0.0001), -decay);
}

float compute_spot_attenuation(vec3 light_dir, vec3 spot_dir, float cos_spot_angle, float inv_spot_attenuation) {
	float cos_theta = dot(-light_dir, normalize(spot_dir));
	if (cos_theta <= cos_spot_angle) {
		return 0.0;
	}
	float spot_rim = clamp((1.0 - cos_theta) / max(1.0 - cos_spot_angle, 1e-4), 0.0, 1.0);
	return max(1.0 - pow(spot_rim, max(inv_spot_attenuation, 1e-4)), 0.0);
}

// Shared SHaRC world-space cascaded spatial hash helpers (RTGI, RT Reflections, VolumetricClouds).
#ifndef SHARC_CAPACITY
#define SHARC_CAPACITY 65536u
#endif
#define SHARC_MASK (SHARC_CAPACITY - 1u)
#define SHARC_MAX_PROBES 4u
#define SHARC_MAX_LEVEL 6u

uint sharc_hash_u32(uint x) {
	x ^= x >> 16u;
	x *= 0x7feb352du;
	x ^= x >> 15u;
	x *= 0x846ca68bu;
	x ^= x >> 16u;
	return x;
}

uint sharc_quantize_normal(vec3 n) {
	vec3 an = abs(n);
	if (an.x >= an.y && an.x >= an.z) {
		return (n.x >= 0.0) ? 0u : 1u;
	} else if (an.y >= an.z) {
		return (n.y >= 0.0) ? 2u : 3u;
	} else {
		return (n.z >= 0.0) ? 4u : 5u;
	}
}

uint sharc_compute_level(vec3 world_pos, vec3 cam_pos, float cell_size) {
	float dist = length(world_pos - cam_pos);
	float base_cell = max(cell_size, 0.05);
	return uint(clamp(floor(log2(max(dist / (base_cell * 12.0), 1.0))), 0.0, float(SHARC_MAX_LEVEL)));
}

void sharc_compute_level_hash(vec3 world_pos, uint nface, uint level, float cell_size, out uint out_slot, out uint out_checksum) {
	float voxel_size = max(cell_size, 0.05) * exp2(float(level));
	ivec3 cell = ivec3(floor(world_pos / voxel_size));

	uint hx = sharc_hash_u32(uint(cell.x) ^ (level * 0x9e3779b9u));
	uint hy = sharc_hash_u32(uint(cell.y) ^ (nface * 0x85ebca6bu));
	uint hz = sharc_hash_u32(uint(cell.z) ^ 0xc2b2ae35u);

	uint h0 = sharc_hash_u32(hx ^ (hy * 0x27d4eb2du) ^ (hz * 0x165667b1u));
	uint h1 = sharc_hash_u32((hx * 0x85ebca6bu) ^ hy ^ (hz * 0x9e3779b9u) ^ (level << 3u) ^ nface);

	out_slot = h0 & SHARC_MASK;
	out_checksum = h1 | 1u; // Guaranteed non-zero.
}
