// Shared Vulkan Inline Ray Tracing (VK_KHR_ray_query) GPU scene definitions and helpers.
// Included by RT Shadows (Phase 2) and designed for reuse by RT Reflections (Phase 3) and HWRT GI (Phase 4).

#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#extension GL_EXT_nonuniform_qualifier : require

#ifndef HWRT_MAX_BINDLESS_TEXTURES
#define HWRT_MAX_BINDLESS_TEXTURES 512
#endif

#ifndef HWRT_SCENE_SET
#define HWRT_SCENE_SET 0
#endif

#define HWRT_MASK_OPAQUE_SHADOW (1u << 0)
#define HWRT_MASK_TRANSLUCENT_SHADOW (1u << 1)
#define HWRT_MASK_ALL_SHADOW (HWRT_MASK_OPAQUE_SHADOW | HWRT_MASK_TRANSLUCENT_SHADOW)
#define HWRT_MASK_OPAQUE_REFLECTION (1u << 2)
#define HWRT_MASK_TRANSLUCENT_REFLECTION (1u << 3)
#define HWRT_MASK_ALL_REFLECTION (HWRT_MASK_OPAQUE_REFLECTION | HWRT_MASK_TRANSLUCENT_REFLECTION)
#define HWRT_MASK_OPAQUE_AO (1u << 4)

#define HWRT_GEOM_FLAG_INDEX_16BIT (1u << 0)
#define HWRT_GEOM_FLAG_COMPRESSED (1u << 1)
#define HWRT_GEOM_FLAG_HAS_UV (1u << 2)
#define HWRT_GEOM_FLAG_HAS_COLOR (1u << 3)
#define HWRT_GEOM_FLAG_HAS_INDEX (1u << 4)
#define HWRT_GEOM_FLAG_POS_COMPRESSED (1u << 5)
#define HWRT_GEOM_FLAG_PROXY_LOD (1u << 6)
#define HWRT_GEOM_FLAG_DYNAMIC_DEFORM (1u << 7)

#define HWRT_MAT_FLAG_TRANSPARENT (1u << 0)
#define HWRT_MAT_FLAG_ALPHA_SCISSOR (1u << 1)
#define HWRT_MAT_FLAG_DOUBLE_SIDED (1u << 2)
#define HWRT_MAT_FLAG_ALBEDO_FROM_VCOLOR (1u << 3)
#define HWRT_MAT_FLAG_VCOLOR_SRGB (1u << 4)
#define HWRT_MAT_FLAG_EMISSION_MULTIPLY (1u << 5)
#define HWRT_MAT_FLAG_UNSHADED (1u << 6)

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
	float emission_energy;
	int metallic_tex_index;
	uint texture_channels;
};

// Shared HWRT GPU Scene descriptor set (defaults to Set 0, overridable via HWRT_SCENE_SET)
layout(set = HWRT_SCENE_SET, binding = 0) uniform accelerationStructureEXT hwrt_tlas;

layout(set = HWRT_SCENE_SET, binding = 1, std430) restrict readonly buffer HWRTInstanceBuffer {
	HWRTInstanceData data[];
}
hwrt_instances;

layout(set = HWRT_SCENE_SET, binding = 2, std430) restrict readonly buffer HWRTMaterialBuffer {
	HWRTMaterialData data[];
}
hwrt_materials;

layout(set = HWRT_SCENE_SET, binding = 3) uniform sampler hwrt_linear_repeat_sampler;
layout(set = HWRT_SCENE_SET, binding = 4) uniform texture2D hwrt_textures[HWRT_MAX_BINDLESS_TEXTURES];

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

vec3 hwrt_fetch_vertex_position(HWRTInstanceData inst, HWRTUintBuffer vtx_buf, uint v_idx) {
	uint word_offset = (v_idx * inst.vertex_stride) >> 2u;
	if (bool(inst.geometry_flags & HWRT_GEOM_FLAG_POS_COMPRESSED)) {
		vec2 xy = unpackUnorm2x16(vtx_buf.data[word_offset]);
		vec2 zw = unpackUnorm2x16(vtx_buf.data[word_offset + 1u]);
		return vec3(xy.x, xy.y, zw.x);
	} else {
		return vec3(
				uintBitsToFloat(vtx_buf.data[word_offset]),
				uintBitsToFloat(vtx_buf.data[word_offset + 1u]),
				uintBitsToFloat(vtx_buf.data[word_offset + 2u]));
	}
}

vec3 hwrt_fetch_triangle_world_normal(HWRTInstanceData inst, uvec3 tri, mat4x3 world_to_object, vec3 ray_dir) {
	if (inst.vertex_address == uint64_t(0)) {
		return -ray_dir;
	}
	HWRTUintBuffer vtx_buf = HWRTUintBuffer(inst.vertex_address);
	vec3 p0 = hwrt_fetch_vertex_position(inst, vtx_buf, tri.x);
	vec3 p1 = hwrt_fetch_vertex_position(inst, vtx_buf, tri.y);
	vec3 p2 = hwrt_fetch_vertex_position(inst, vtx_buf, tri.z);
	vec3 obj_n = cross(p1 - p0, p2 - p0);
	// Covariant normal transform: n_world = transpose(mat3(world_to_object)) * obj_n = obj_n * mat3(world_to_object).
	vec3 world_n = obj_n * mat3(world_to_object);
	float len2 = dot(world_n, world_n);
	if (len2 < 1e-12) {
		return -ray_dir;
	}
	world_n *= inversesqrt(len2);
	if (dot(world_n, ray_dir) > 0.0) {
		world_n = -world_n;
	}
	return world_n;
}

float hwrt_extract_channel(vec4 tex, uint ch) {
	if (ch == 0u) {
		return tex.r;
	} else if (ch == 1u) {
		return tex.g;
	} else if (ch == 2u) {
		return tex.b;
	} else if (ch == 3u) {
		return tex.a;
	}
	return dot(tex.rgb, vec3(0.3333333));
}

void hwrt_evaluate_surface_material(
		HWRTInstanceData inst,
		HWRTMaterialData mat,
		uvec3 tri,
		vec2 bary,
		out vec4 out_albedo,
		out vec3 out_emission,
		out float out_roughness,
		out float out_metallic) {
	out_albedo = mat.albedo_color * inst.instance_color;
	out_emission = mat.emission_roughness.rgb;
	out_roughness = clamp(mat.emission_roughness.a, 0.0, 1.0);
	out_metallic = clamp(mat.uv1_scale_metallic.a, 0.0, 1.0);

	bool need_uv = (mat.albedo_tex_index >= 0) || (mat.roughness_tex_index >= 0) || (mat.metallic_tex_index >= 0) || (mat.emission_tex_index >= 0);
	vec2 uv = vec2(0.0);
	if (need_uv) {
		uv = hwrt_fetch_triangle_uv(inst, tri, bary);
		uv = uv * mat.uv1_scale_metallic.xy + mat.uv1_offset_trans.xy;
	}

	if (mat.albedo_tex_index >= 0 && mat.albedo_tex_index < HWRT_MAX_BINDLESS_TEXTURES) {
		vec4 tex = textureLod(sampler2D(hwrt_textures[nonuniformEXT(mat.albedo_tex_index)], hwrt_linear_repeat_sampler), uv, 0.0);
		out_albedo *= tex;
	}

	if (bool(mat.flags & HWRT_MAT_FLAG_ALBEDO_FROM_VCOLOR)) {
		vec4 vc = hwrt_fetch_triangle_color(inst, tri, bary, bool(mat.flags & HWRT_MAT_FLAG_VCOLOR_SRGB));
		out_albedo *= vc;
	}

	bool has_rough_tex = (mat.roughness_tex_index >= 0 && mat.roughness_tex_index < HWRT_MAX_BINDLESS_TEXTURES);
	bool has_metal_tex = (mat.metallic_tex_index >= 0 && mat.metallic_tex_index < HWRT_MAX_BINDLESS_TEXTURES);
	uint r_ch = mat.texture_channels & 7u;
	uint m_ch = (mat.texture_channels >> 3u) & 7u;

	if (has_rough_tex && has_metal_tex && mat.roughness_tex_index == mat.metallic_tex_index) {
		// Single texture tap for glTF / ORM packed roughness+metallic textures.
		vec4 orm_tex = textureLod(sampler2D(hwrt_textures[nonuniformEXT(mat.roughness_tex_index)], hwrt_linear_repeat_sampler), uv, 0.0);
		out_roughness = clamp(out_roughness * hwrt_extract_channel(orm_tex, r_ch), 0.0, 1.0);
		out_metallic = clamp(out_metallic * hwrt_extract_channel(orm_tex, m_ch), 0.0, 1.0);
	} else {
		if (has_rough_tex) {
			vec4 r_sample = textureLod(sampler2D(hwrt_textures[nonuniformEXT(mat.roughness_tex_index)], hwrt_linear_repeat_sampler), uv, 0.0);
			out_roughness = clamp(out_roughness * hwrt_extract_channel(r_sample, r_ch), 0.0, 1.0);
		}
		if (has_metal_tex) {
			vec4 m_sample = textureLod(sampler2D(hwrt_textures[nonuniformEXT(mat.metallic_tex_index)], hwrt_linear_repeat_sampler), uv, 0.0);
			out_metallic = clamp(out_metallic * hwrt_extract_channel(m_sample, m_ch), 0.0, 1.0);
		}
	}

	if (mat.emission_tex_index >= 0 && mat.emission_tex_index < HWRT_MAX_BINDLESS_TEXTURES) {
		vec3 e_tex = textureLod(sampler2D(hwrt_textures[nonuniformEXT(mat.emission_tex_index)], hwrt_linear_repeat_sampler), uv, 0.0).rgb;
		if (bool(mat.flags & HWRT_MAT_FLAG_EMISSION_MULTIPLY)) {
			out_emission *= e_tex;
		} else {
			out_emission += e_tex * mat.emission_energy;
		}
	}
}
