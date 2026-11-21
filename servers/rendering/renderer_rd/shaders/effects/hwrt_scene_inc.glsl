// Shared Vulkan Inline Ray Tracing (VK_KHR_ray_query) GPU scene definitions and helpers.
// Included by RT Shadows (Phase 2) and designed for reuse by RT Reflections (Phase 3) and HWRT GI (Phase 4).

#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#extension GL_EXT_nonuniform_qualifier : require

#ifndef HWRT_MAX_BINDLESS_TEXTURES
#define HWRT_MAX_BINDLESS_TEXTURES 256
#endif

#define HWRT_MASK_OPAQUE_SHADOW (1u << 0)
#define HWRT_MASK_TRANSLUCENT_SHADOW (1u << 1)
#define HWRT_MASK_ALL_SHADOW (HWRT_MASK_OPAQUE_SHADOW | HWRT_MASK_TRANSLUCENT_SHADOW)

#define HWRT_GEOM_FLAG_INDEX_16BIT (1u << 0)
#define HWRT_GEOM_FLAG_COMPRESSED (1u << 1)
#define HWRT_GEOM_FLAG_HAS_UV (1u << 2)
#define HWRT_GEOM_FLAG_HAS_COLOR (1u << 3)
#define HWRT_GEOM_FLAG_HAS_INDEX (1u << 4)

#define HWRT_MAT_FLAG_TRANSPARENT (1u << 0)
#define HWRT_MAT_FLAG_ALPHA_SCISSOR (1u << 1)
#define HWRT_MAT_FLAG_DOUBLE_SIDED (1u << 2)
#define HWRT_MAT_FLAG_ALBEDO_FROM_VCOLOR (1u << 3)
#define HWRT_MAT_FLAG_VCOLOR_SRGB (1u << 4)

layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer HWRTUintBuffer {
	uint data[];
};

struct HWRTInstanceData {
	uint64_t vertex_address;
	uint64_t attribute_address;
	uint64_t index_address;
	uint material_index;
	uint geometry_flags;
	uint vertex_stride;
	uint attribute_stride;
	uint uv_offset;
	uint color_offset;
	vec4 aabb_position;
	vec4 aabb_size;
	vec4 uv_scale;
	vec4 instance_color;
};

struct HWRTMaterialData {
	vec4 albedo_color;       // linear rgb, alpha
	vec4 emission_roughness; // linear emission rgb, roughness
	vec4 uv1_scale_metallic; // uv1_scale.xyz, metallic
	vec4 uv1_offset_trans;   // uv1_offset.xyz, shadow_transmittance
	int albedo_tex_index;
	int roughness_tex_index;
	int emission_tex_index;
	uint flags;
	float alpha_scissor_threshold;
	float pad0;
	float pad1;
	float pad2;
};

// Set 0: Shared HWRT GPU Scene
layout(set = 0, binding = 0) uniform accelerationStructureEXT hwrt_tlas;

layout(set = 0, binding = 1, std430) restrict readonly buffer HWRTInstanceBuffer {
	HWRTInstanceData data[];
}
hwrt_instances;

layout(set = 0, binding = 2, std430) restrict readonly buffer HWRTMaterialBuffer {
	HWRTMaterialData data[];
}
hwrt_materials;

layout(set = 0, binding = 3) uniform sampler hwrt_linear_repeat_sampler;
layout(set = 0, binding = 4) uniform texture2D hwrt_textures[HWRT_MAX_BINDLESS_TEXTURES];

uvec3 hwrt_fetch_triangle_indices(HWRTInstanceData inst, uint prim_id) {
	if (!bool(inst.geometry_flags & HWRT_GEOM_FLAG_HAS_INDEX) || inst.index_address == uint64_t(0)) {
		uint base = prim_id * 3u;
		return uvec3(base, base + 1u, base + 2u);
	}

	HWRTUintBuffer idx_buf = HWRTUintBuffer(inst.index_address);
	uint base = prim_id * 3u;
	if (bool(inst.geometry_flags & HWRT_GEOM_FLAG_INDEX_16BIT)) {
		uint i0 = base;
		uint i1 = base + 1u;
		uint i2 = base + 2u;
		uint w0 = idx_buf.data[i0 >> 1u];
		uint w1 = idx_buf.data[i1 >> 1u];
		uint w2 = idx_buf.data[i2 >> 1u];
		uint v0 = ((i0 & 1u) != 0u) ? (w0 >> 16u) : (w0 & 0xFFFFu);
		uint v1 = ((i1 & 1u) != 0u) ? (w1 >> 16u) : (w1 & 0xFFFFu);
		uint v2 = ((i2 & 1u) != 0u) ? (w2 >> 16u) : (w2 & 0xFFFFu);
		return uvec3(v0, v1, v2);
	} else {
		return uvec3(idx_buf.data[base], idx_buf.data[base + 1u], idx_buf.data[base + 2u]);
	}
}

vec2 hwrt_fetch_vertex_uv(HWRTInstanceData inst, HWRTUintBuffer attr_buf, uint v_idx) {
	uint word_offset = (v_idx * inst.attribute_stride + inst.uv_offset) >> 2u;
	vec2 uv;
	if (bool(inst.geometry_flags & HWRT_GEOM_FLAG_COMPRESSED)) {
		uv = unpackUnorm2x16(attr_buf.data[word_offset]);
		if (inst.uv_scale != vec4(0.0)) {
			uv = (uv - 0.5) * inst.uv_scale.xy;
		}
	} else {
		uv = vec2(
				uintBitsToFloat(attr_buf.data[word_offset]),
				uintBitsToFloat(attr_buf.data[word_offset + 1u]));
	}
	return uv;
}

vec2 hwrt_fetch_triangle_uv(HWRTInstanceData inst, uvec3 tri, vec2 bary) {
	if (!bool(inst.geometry_flags & HWRT_GEOM_FLAG_HAS_UV) || inst.attribute_address == uint64_t(0)) {
		return vec2(0.0);
	}
	HWRTUintBuffer attr_buf = HWRTUintBuffer(inst.attribute_address);
	vec2 uv0 = hwrt_fetch_vertex_uv(inst, attr_buf, tri.x);
	vec2 uv1 = hwrt_fetch_vertex_uv(inst, attr_buf, tri.y);
	vec2 uv2 = hwrt_fetch_vertex_uv(inst, attr_buf, tri.z);
	float w = 1.0 - bary.x - bary.y;
	return uv0 * w + uv1 * bary.x + uv2 * bary.y;
}

vec3 hwrt_srgb_to_linear(vec3 c) {
	return mix(pow((c + vec3(0.055)) * (1.0 / 1.055), vec3(2.4)), c * (1.0 / 12.92), lessThan(c, vec3(0.04045)));
}

vec4 hwrt_fetch_triangle_color(HWRTInstanceData inst, uvec3 tri, vec2 bary, bool is_srgb) {
	if (!bool(inst.geometry_flags & HWRT_GEOM_FLAG_HAS_COLOR) || inst.attribute_address == uint64_t(0)) {
		return vec4(1.0);
	}
	HWRTUintBuffer attr_buf = HWRTUintBuffer(inst.attribute_address);
	vec4 c0 = unpackUnorm4x8(attr_buf.data[(tri.x * inst.attribute_stride + inst.color_offset) >> 2u]);
	vec4 c1 = unpackUnorm4x8(attr_buf.data[(tri.y * inst.attribute_stride + inst.color_offset) >> 2u]);
	vec4 c2 = unpackUnorm4x8(attr_buf.data[(tri.z * inst.attribute_stride + inst.color_offset) >> 2u]);
	float w = 1.0 - bary.x - bary.y;
	vec4 c = c0 * w + c1 * bary.x + c2 * bary.y;
	if (is_srgb) {
		c.rgb = hwrt_srgb_to_linear(c.rgb);
	}
	return c;
}

vec4 hwrt_evaluate_albedo_alpha(HWRTInstanceData inst, HWRTMaterialData mat, uint prim_id, vec2 bary) {
	vec4 result = mat.albedo_color * inst.instance_color;
	bool need_tri = (mat.albedo_tex_index >= 0) || bool(mat.flags & HWRT_MAT_FLAG_ALBEDO_FROM_VCOLOR);
	if (!need_tri) {
		return result;
	}

	uvec3 tri = hwrt_fetch_triangle_indices(inst, prim_id);

	if (mat.albedo_tex_index >= 0 && mat.albedo_tex_index < HWRT_MAX_BINDLESS_TEXTURES) {
		vec2 uv = hwrt_fetch_triangle_uv(inst, tri, bary);
		uv = uv * mat.uv1_scale_metallic.xy + mat.uv1_offset_trans.xy;
		vec4 tex = textureLod(sampler2D(hwrt_textures[nonuniformEXT(mat.albedo_tex_index)], hwrt_linear_repeat_sampler), uv, 0.0);
		result *= tex;
	}

	if (bool(mat.flags & HWRT_MAT_FLAG_ALBEDO_FROM_VCOLOR)) {
		vec4 vc = hwrt_fetch_triangle_color(inst, tri, bary, bool(mat.flags & HWRT_MAT_FLAG_VCOLOR_SRGB));
		result *= vc;
	}

	return result;
}
