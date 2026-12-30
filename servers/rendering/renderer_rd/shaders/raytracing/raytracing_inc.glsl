// Shared definitions for raytracing shaders (raygen, miss, closest_hit, any_hit).
// Must be included before scene_data_inc.glsl since it defines MAX_VIEWS.
#include "../oct_inc.glsl"

#define MAX_VIEWS 2

#ifndef PI
#define PI 3.141592653589f
#endif

// ============================================================================
// RT_PARAMS INDICES - Must match RT_PARAM_* in scene_shader_raytracing.h
// ============================================================================
// rt_params is a vec4[4] uniform buffer (16 floats total)
// Access: rt_params[idx >> 2][idx & 3] or get_rt_param(idx)
#define RT_PARAM_VIS_MODE 0 // rt_params[0].x - Debug visualization mode (0 = disabled)
#define RT_PARAM_SAMPLE_COUNT 1 // rt_params[0].y - Samples per pixel
#define RT_PARAM_MAX_BOUNCES 2 // rt_params[0].z - Maximum ray bounces
#define RT_PARAM_DENOISER 3 // rt_params[0].w - Denoiser selection (0=none, 1=DLSS RR)
#define RT_PARAM_VOLUMETRIC_FOG_INV_LENGTH 4 // rt_params[1].x - 1 / volumetric_fog_length (0 = disabled)
#define RT_PARAM_VOLUMETRIC_FOG_DETAIL_SPREAD 5 // rt_params[1].y - 1 / volumetric_fog_detail_spread
#define RT_PARAM_VOLUMETRIC_FOG_SKY_AFFECT 6 // rt_params[1].z - volumetric_fog_sky_affect
#define RT_PARAM_VOLUMETRIC_FOG_LEGACY_BLEND 7 // rt_params[1].w - 1.0 if fog_use_legacy_blending else 0.0
#define RT_PARAM_AREA_LIGHT_COUNT 8 // rt_params[2].x - Number of active RT_LIGHT_TYPE_AREA lights
#define RT_PARAM_SCENE_ALPHA 9 // 0 = opaque, 1 = reactive, 2 = coverage
// Indices 10-13 reserved for future use
#define RT_PARAM_LIGHT_COUNT 14 // rt_params[3].z - Number of active lights in light buffer
#define RT_PARAM_FRAME_INDEX 15 // rt_params[3].w - Frame counter for temporal variation

// ============================================================================
// PATHTRACING PAYLOAD (36 bytes, fp16/unorm-packed)
// ============================================================================
// Radiance (r) and throughput (T) interleaved as fp16 into 3 uints:
//   [0]=rg, [1]=bR, [2]=GB  (packHalf2x16 pairs).
// The next-bounce origin is not stored: raygen reconstructs it from the
// current ray and hit_t as `offset_ray_origin(ray_origin + ray_dir * hit_t,
// offset_normal)`. The offset normal and next direction are stored as
// 16-bit unorm octahedral pairs (effective angular error <~0.001 deg,
// below the 8-bit normal quantization baked into offset_ray_origin).
// packed_mis carries packHalf2x16(vec2(brdf_pdf, light_select_pdf)) for
// Balance Heuristic MIS on area light bounce intersections.
// Use PathState + path_pack/path_unpack for fp32 working copies.

struct PathPayload {
	uint packed_rt[3]; // 12 bytes - radiance+throughput interleaved as fp16
	uint packed_bounces_flags; //  4 bytes - [flags:8][unused:8][diffuse:8][total:8]
	uint rng_state; //  4 bytes - RNG state for PCG
	float hit_t; //  4 bytes - ray distance, used by raygen to rebuild origin & MIS occlusion
	uint oct_offset_nrm; //  4 bytes - packUnorm2x16(vec3_to_oct(offset normal))
	uint oct_next_dir; //  4 bytes - packUnorm2x16(vec3_to_oct(next direction))
	uint packed_mis; //  4 bytes - packHalf2x16(vec2(brdf_pdf, light_select_pdf))
};

/// Unpacked fp32 working copy of the payload.
struct PathState {
	vec3 radiance;
	vec3 throughput;
	uint packed_bounces_flags;
	uint rng_state;
	float hit_t;
	vec3 offset_normal;
	vec3 next_ray_dir;
	float brdf_pdf;
	float light_select_pdf;
};

PathState path_unpack(PathPayload p) {
	PathState s;
	vec2 rg = unpackHalf2x16(p.packed_rt[0]);
	vec2 bR = unpackHalf2x16(p.packed_rt[1]);
	vec2 GB = unpackHalf2x16(p.packed_rt[2]);
	s.radiance = max(vec3(rg.x, rg.y, bR.x), vec3(0.0));
	s.throughput = max(vec3(bR.y, GB.x, GB.y), vec3(0.0));
	s.packed_bounces_flags = p.packed_bounces_flags;
	s.rng_state = p.rng_state;
	s.hit_t = p.hit_t;
	s.offset_normal = oct_to_vec3(unpackUnorm2x16(p.oct_offset_nrm) * 2.0 - 1.0);
	s.next_ray_dir = oct_to_vec3(unpackUnorm2x16(p.oct_next_dir) * 2.0 - 1.0);
	vec2 mis = unpackHalf2x16(p.packed_mis);
	s.brdf_pdf = max(mis.x, 0.0);
	s.light_select_pdf = max(mis.y, 0.0);
	return s;
}

vec3 rt_sanitize_fp16(vec3 v) {
	const float FP16_MAX = 65504.0;
	return vec3(
			(isnan(v.x) || isinf(v.x)) ? 0.0 : clamp(v.x, 0.0, FP16_MAX),
			(isnan(v.y) || isinf(v.y)) ? 0.0 : clamp(v.y, 0.0, FP16_MAX),
			(isnan(v.z) || isinf(v.z)) ? 0.0 : clamp(v.z, 0.0, FP16_MAX));
}

void path_pack(inout PathPayload p, PathState s) {
	vec3 r = rt_sanitize_fp16(s.radiance);
	vec3 t = rt_sanitize_fp16(s.throughput);
	p.packed_rt[0] = packHalf2x16(vec2(r.r, r.g));
	p.packed_rt[1] = packHalf2x16(vec2(r.b, t.r));
	p.packed_rt[2] = packHalf2x16(vec2(t.g, t.b));
	p.packed_bounces_flags = s.packed_bounces_flags;
	p.rng_state = s.rng_state;
	p.hit_t = s.hit_t;
	p.oct_offset_nrm = packUnorm2x16(vec3_to_oct(s.offset_normal));
	p.oct_next_dir = packUnorm2x16(vec3_to_oct(s.next_ray_dir));
	float bp = (isnan(s.brdf_pdf) || isinf(s.brdf_pdf)) ? 65504.0 : clamp(s.brdf_pdf, 0.0, 65504.0);
	float lp = (isnan(s.light_select_pdf) || isinf(s.light_select_pdf)) ? 0.0 : clamp(s.light_select_pdf, 0.0, 65504.0);
	p.packed_mis = packHalf2x16(vec2(bp, lp));
}

// Bounce count helpers (bits 0-7: total, bits 8-15: diffuse)
uint get_total_bounces(uint packed) {
	return packed & 0xFFu;
}
uint get_diffuse_bounces(uint packed) {
	return (packed >> 8u) & 0xFFu;
}
uint pack_bounces(uint total, uint diffuse) {
	return total | (diffuse << 8u);
}
uint inc_total_bounce(uint packed) {
	return packed + 1u;
}
uint inc_diffuse_bounce(uint packed) {
	return packed + 0x101u;
} // +1 to both total and diffuse

// Sample 0 flag (bit 24) - only write DLSS RR outputs on first sample
const uint SAMPLE_ZERO_FLAG = (1u << 24);
uint set_sample_zero(uint packed) {
	return packed | SAMPLE_ZERO_FLAG;
}
bool is_sample_zero(uint packed) {
	return (packed & SAMPLE_ZERO_FLAG) != 0u;
}

// Shadow ray flag (bit 25) - indicates this ray is a shadow/occlusion test
const uint SHADOW_RAY_FLAG = (1u << 25);
uint set_shadow_ray(uint packed) {
	return packed | SHADOW_RAY_FLAG;
}
bool is_shadow_ray(uint packed) {
	return (packed & SHADOW_RAY_FLAG) != 0u;
}

const uint PATH_TERMINATED_FLAG = (1u << 26);
uint set_path_terminated(uint packed) {
	return packed | PATH_TERMINATED_FLAG;
}
uint clear_path_terminated(uint packed) {
	return packed & ~PATH_TERMINATED_FLAG;
}
bool is_path_terminated(uint packed) {
	return (packed & PATH_TERMINATED_FLAG) != 0u;
}

const uint SPECULAR_BOUNCE_FLAG = (1u << 27);
uint set_specular_bounce(uint packed) {
	return packed | SPECULAR_BOUNCE_FLAG;
}
uint clear_specular_bounce(uint packed) {
	return packed & ~SPECULAR_BOUNCE_FLAG;
}
bool is_specular_bounce(uint packed) {
	return (packed & SPECULAR_BOUNCE_FLAG) != 0u;
}

const uint DELTA_BOUNCE_FLAG = (1u << 28);
uint set_delta_bounce(uint packed) {
	return packed | DELTA_BOUNCE_FLAG;
}
uint clear_delta_bounce(uint packed) {
	return packed & ~DELTA_BOUNCE_FLAG;
}
bool is_delta_bounce(uint packed) {
	return (packed & DELTA_BOUNCE_FLAG) != 0u;
}

// Bounce limits
#define MAX_DIFFUSE_BOUNCES 2u
#define MAX_DENOISER_SPECULAR_HIT_THRESHOLD 0.25

// ============================================================================
// CONSTANTS
// ============================================================================
const uint OFFSET_NONE = 0xFFFFFFFFu;
const uint FLAG_COMPRESSED = 1u;
const uint FLAG_PROCEDURAL = 2u;
// Set when the BLAS uses a per-frame-deformed vertex buffer.
const uint FLAG_DEFORMED = 4u;
// Set when the attribute buffer stores compressed UNORM16 UVs (independent of position compression).
const uint FLAG_ATTR_COMPRESSED = 8u;

// ============================================================================
// RANDOM NUMBER GENERATION - PCG (Permuted Congruential Generator)
// ============================================================================

/// PCG random number generator - improved XSH-RR variant with better avalanche
uint pcg_hash(uint seed) {
	uint state = seed * 747796405u + 2891336453u;
	uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
	return (word >> 22u) ^ word;
}

/// Initialize RNG state with improved mixing to eliminate patterns
uint init_rng(uvec2 pixel, uint frame, uint sample_idx) {
	// Use Wang hash for better mixing - eliminates linear patterns
	uint seed = pixel.x + pixel.y * 65536u + frame * 1000000u + sample_idx * 100000000u;
	return pcg_hash(seed);
}

/// Random float in [0, 1)
float rand(inout uint state) {
	state = pcg_hash(state);
	return float(state) / 4294967296.0;
}

/// Random vec2 in [0, 1)
vec2 rand2(inout uint state) {
	return vec2(rand(state), rand(state));
}

// ============================================================================
// RAY ORIGIN OFFSET (prevents self-intersection)
// Wachter-Binder method: offsets in integer float representation so the
// displacement scales naturally with position magnitude.
// ============================================================================
float _offset_component(float p, float n_comp, int of_comp) {
	const float origin = 1.0 / 32.0;
	const float float_scale = 1.0 / 65536.0;
	int shifted = floatBitsToInt(p) + ((p >= 0.0) ? of_comp : -of_comp);
	float p_i = intBitsToFloat(shifted);
	return (abs(p) < origin) ? (p + float_scale * n_comp) : p_i;
}

vec3 offset_ray_origin(vec3 p, vec3 n) {
	const float int_scale = 256.0;
	ivec3 of = ivec3(int_scale * n);
	return vec3(
			_offset_component(p.x, n.x, of.x),
			_offset_component(p.y, n.y, of.y),
			_offset_component(p.z, n.z, of.z));
}
