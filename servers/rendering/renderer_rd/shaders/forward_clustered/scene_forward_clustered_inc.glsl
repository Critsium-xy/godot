#define M_PI 3.14159265359
#define M_TAU 6.28318530718
#define ROUGHNESS_MAX_LOD 5

#define MAX_VOXEL_GI_INSTANCES 8
#define MAX_VIEWS 2

#extension GL_KHR_shader_subgroup_ballot : enable
#extension GL_KHR_shader_subgroup_arithmetic : enable

#include "../cluster_data_inc.glsl"
#include "../decal_data_inc.glsl"
#include "../oct_inc.glsl"
#include "../scene_data_inc.glsl"

#if !defined(MODE_RENDER_DEPTH) || defined(MODE_RENDER_MATERIAL) || defined(MODE_RENDER_SDF) || defined(MODE_RENDER_NORMAL_ROUGHNESS) || defined(MODE_RENDER_VOXEL_GI) || defined(TANGENT_USED) || defined(NORMAL_MAP_USED) || defined(BENT_NORMAL_MAP_USED) || defined(LIGHT_ANISOTROPY_USED)
#ifndef NORMAL_USED
#define NORMAL_USED
#endif
#endif

#if !defined(TANGENT_USED) && (defined(NORMAL_MAP_USED) || defined(BENT_NORMAL_MAP_USED) || defined(LIGHT_ANISOTROPY_USED))
#define TANGENT_USED
#endif

layout(push_constant, std430) uniform DrawCall {
	uint instance_index;
	uint uv_offset;
	uint multimesh_motion_vectors_current_offset;
	uint multimesh_motion_vectors_previous_offset;
#ifdef UBERSHADER
	uint sc_packed_0;
	uint sc_packed_1;
	uint sc_packed_2;
	uint uc_packed_0;
#endif
}
draw_call;

/* Specialization Constants */

#ifdef UBERSHADER

#define POLYGON_CULL_DISABLED 0
#define POLYGON_CULL_FRONT 1
#define POLYGON_CULL_BACK 2

// Pull the constants from the draw call's push constants.
uint sc_packed_0() {
	return draw_call.sc_packed_0;
}

uint sc_packed_1() {
	return draw_call.sc_packed_1;
}

uint uc_cull_mode() {
	return (draw_call.uc_packed_0 >> 0) & 3U;
}

#else

// Pull the constants from the pipeline's specialization constants.
layout(constant_id = 0) const uint pso_sc_packed_0 = 0;
layout(constant_id = 1) const uint pso_sc_packed_1 = 0;

uint sc_packed_0() {
	return pso_sc_packed_0;
}

uint sc_packed_1() {
	return pso_sc_packed_1;
}

#endif

bool sc_use_forward_gi() {
	return ((sc_packed_0() >> 0) & 1U) != 0;
}

bool sc_use_light_projector() {
	return ((sc_packed_0() >> 1) & 1U) != 0;
}

bool sc_use_light_soft_shadows() {
	return ((sc_packed_0() >> 2) & 1U) != 0;
}

bool sc_use_directional_soft_shadows() {
	return ((sc_packed_0() >> 3) & 1U) != 0;
}

bool sc_decal_use_mipmaps() {
	return ((sc_packed_0() >> 4) & 1U) != 0;
}

bool sc_projector_use_mipmaps() {
	return ((sc_packed_0() >> 5) & 1U) != 0;
}

bool sc_use_depth_fog() {
	return ((sc_packed_0() >> 6) & 1U) != 0;
}

bool sc_use_lightmap_bicubic_filter() {
	return ((sc_packed_0() >> 7) & 1U) != 0;
}

uint sc_soft_shadow_samples() {
	return (sc_packed_0() >> 8) & 63U;
}

uint sc_penumbra_shadow_samples() {
	return (sc_packed_0() >> 14) & 63U;
}

uint sc_directional_soft_shadow_samples() {
	return (sc_packed_0() >> 20) & 63U;
}

uint sc_directional_penumbra_shadow_samples() {
	return (sc_packed_0() >> 26) & 63U;
}

bool sc_multimesh() {
	return ((sc_packed_1() >> 0) & 1U) != 0;
}

bool sc_multimesh_format_2d() {
	return ((sc_packed_1() >> 1) & 1U) != 0;
}

bool sc_multimesh_has_color() {
	return ((sc_packed_1() >> 2) & 1U) != 0;
}

bool sc_multimesh_has_custom_data() {
	return ((sc_packed_1() >> 3) & 1U) != 0;
}

bool sc_fog_use_legacy_blending() {
	return ((sc_packed_1() >> 4) & 1U) != 0;
}

bool sc_cluster_has_area_light() {
	return ((sc_packed_1() >> 5) & 1U) != 0;
}

bool sc_use_lightmap_specular() {
	return ((sc_packed_1() >> 6) & 1U) != 0;
}

bool sc_material_feedback() {
	return ((sc_packed_1() >> 7) & 1U) != 0;
}

float sc_luminance_multiplier() {
	// Not used in clustered renderer but we share some code with the mobile renderer that requires this.
	return 1.0;
}

layout(constant_id = 2) const bool sc_emulate_point_size = false;

#ifdef POINT_SIZE_USED

#define VERTEX_INDEX (sc_emulate_point_size ? gl_InstanceIndex : gl_VertexIndex)
#define INSTANCE_INDEX (sc_emulate_point_size ? (gl_VertexIndex / 6) : gl_InstanceIndex)

#else

#define VERTEX_INDEX gl_VertexIndex
#define INSTANCE_INDEX gl_InstanceIndex

#endif

#define REFLECTION_MULTIPLIER 1.0

#define HDDAGI_MAX_CASCADES 8

/* Set 0: Base Pass (never changes) */

#include "../light_data_inc.glsl"

layout(set = 0, binding = 2) uniform sampler shadow_sampler;

#define INSTANCE_FLAGS_USE_RT_REFLECTIONS (1 << 0)
#define INSTANCE_FLAGS_USE_TRANSPARENT_RT_REFLECTIONS (1 << 1)
#define INSTANCE_FLAGS_DYNAMIC (1 << 3)
#define INSTANCE_FLAGS_NON_UNIFORM_SCALE (1 << 4)
#define INSTANCE_FLAGS_USE_GI_BUFFERS (1 << 5)
#define INSTANCE_FLAGS_USE_HDDAGI (1 << 6)
#define INSTANCE_FLAGS_USE_LIGHTMAP_CAPTURE (1 << 7)
#define INSTANCE_FLAGS_USE_LIGHTMAP (1 << 8)
#define INSTANCE_FLAGS_USE_SH_LIGHTMAP (1 << 9)
#define INSTANCE_FLAGS_USE_VOXEL_GI (1 << 10)
#define INSTANCE_FLAGS_PARTICLES (1 << 11)
#define INSTANCE_FLAGS_PARTICLE_TRAIL_SHIFT 16
#define INSTANCE_FLAGS_FADE_SHIFT 24
//3 bits of stride
#define INSTANCE_FLAGS_PARTICLE_TRAIL_MASK 0xFF

#define SCREEN_SPACE_EFFECTS_FLAGS_USE_SSAO (1 << 0)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_SSIL (1 << 1)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_SSR (1 << 2)
#define SCREEN_SPACE_EFFECTS_FLAGS_RESOLVE_SSR (1 << 3)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_SSCS (1 << 4)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_TRANSPARENT_SSR (1 << 5)
#define SCREEN_SPACE_EFFECTS_FLAGS_HDDAGI_UNIFIED_SPECULAR (1 << 6)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_RT_SHADOWS (1 << 7)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_RT_REFLECTIONS (1 << 8)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_TRANSPARENT_RT_REFLECTIONS (1 << 9)
#define SCREEN_SPACE_EFFECTS_FLAGS_HYBRID_SSR_RT (1 << 10)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_RTAO_BENT_NORMAL (1 << 11)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_RTAO_SPEC_OCCLUSION (1 << 12)
#define SCREEN_SPACE_EFFECTS_FLAGS_USE_RT_GI (1 << 13)
#define SCREEN_SPACE_EFFECTS_FLAGS_RT_SHADOWS_COMBINE_RASTER (1 << 14)
#define CLUSTERED_RT_SHADOWS_SUPPORTED

layout(set = 0, binding = 3, std430) restrict readonly buffer OmniLights {
	LightData data[];
}
omni_lights;

layout(set = 0, binding = 4, std430) restrict readonly buffer SpotLights {
	LightData data[];
}
spot_lights;

layout(set = 0, binding = 5, std430) restrict readonly buffer AreaLights {
	LightData data[];
}
area_lights;

layout(set = 0, binding = 6, std430) restrict readonly buffer ReflectionProbeData {
	ReflectionData data[];
}
reflections;

layout(set = 0, binding = 7, std140) uniform DirectionalLights {
	DirectionalLightData data[MAX_DIRECTIONAL_LIGHT_DATA_STRUCTS];
}
directional_lights;

#define LIGHTMAP_FLAG_USE_DIRECTION 1
#define LIGHTMAP_FLAG_USE_SPECULAR_DIRECTION 2

#define LIGHTMAP_SHADOWMASK_MODE_NONE 0
#define LIGHTMAP_SHADOWMASK_MODE_REPLACE 1
#define LIGHTMAP_SHADOWMASK_MODE_OVERLAY 2
#define LIGHTMAP_SHADOWMASK_MODE_ONLY 3

struct Lightmap {
	mat3x4 normal_xform_and_specular_intensity; // "normal_xform" is the 3x3 matrix. "specular_intensity" is the 4th row of the 1st column.
	vec2 light_texture_size;
	float exposure_normalization;
	uint flags;
};

layout(set = 0, binding = 8, std140) restrict readonly buffer Lightmaps {
	Lightmap data[];
}
lightmaps;

struct LightmapCapture {
	vec4 sh[9];
};

layout(set = 0, binding = 9, std140) restrict readonly buffer LightmapCaptures {
	LightmapCapture data[];
}
lightmap_captures;

layout(set = 0, binding = 10) uniform texture2D decal_atlas;
layout(set = 0, binding = 11) uniform texture2D decal_atlas_srgb;

layout(set = 0, binding = 12, std430) restrict readonly buffer Decals {
	DecalData data[];
}
decals;

layout(set = 0, binding = 13, std430) restrict readonly buffer GlobalShaderUniformData {
	vec4 data[];
}
global_shader_uniforms;

struct HDDAGIProbeCascadeData {
	vec3 position;
	float to_probe;

	ivec3 region_world_offset;
	float to_cell; // 1/bounds * grid_size

	vec3 blend_position;
	float exposure_normalization;

	uvec4 pad2;
};

layout(set = 0, binding = 14, std140) uniform HDDAGI {
	ivec3 grid_size;
	int max_cascades;

	float normal_bias;
	float energy;
	float y_mult;
	float reflection_bias;

	ivec3 probe_axis_size;
	uint pad;

	uvec4 pad3;

	HDDAGIProbeCascadeData cascades[HDDAGI_MAX_CASCADES];
}
hddagi;

layout(set = 0, binding = 15) uniform sampler DEFAULT_SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP;

layout(set = 0, binding = 16) uniform texture2D best_fit_normal_texture;

layout(set = 0, binding = 17) uniform texture2D dfg;

layout(set = 0, binding = 18) uniform texture2D ltc_lut1;

layout(set = 0, binding = 19) uniform texture2D ltc_lut2;

layout(set = 0, binding = 20) uniform texture2D area_light_atlas;
/* Set 1: Render Pass (changes per render pass) */

layout(set = 1, binding = 0, std140) uniform SceneDataBlock {
	SceneData data;
	SceneData prev_data;
}
scene_data_block;

struct ImplementationData {
	uint cluster_shift;
	uint cluster_width;
	uint cluster_type_size;
	uint max_cluster_element_count_div_32;

	uint ss_effects_flags;
	float ssao_light_affect;
	float ssao_ao_affect;
	uint pad1;

	mat4 sdf_to_bounds;

	ivec3 sdf_offset;
	uint sdf_capture_axis;

	ivec3 sdf_size;
	bool gi_upscale_for_msaa;

	bool volumetric_fog_enabled;
	float volumetric_fog_inv_length;
	float volumetric_fog_detail_spread;
	uint volumetric_fog_pad;

	vec4 cloud_shadow_bounds; // xy = center_xz, z = inv_size (0 = disabled), w = cloud_floor
	vec4 cloud_shadow_light_dir_ceiling; // xyz = world light dir toward sun/moon, w = cloud_ceiling
	vec4 cloud_vol_shadow_bounds; // xy = vol_center_xz, z = vol_inv_size (0 = disabled), w = vol_min_y
	vec4 cloud_vol_shadow_light_dir_max_y; // xyz = world light dir toward sun/moon, w = vol_max_y
	vec4 cloud_trans_params; // x = transparent occlusion active (1.0/0.0), y = local volume shadow count for local lights, zw = reserved
	vec4 local_vol_shadow_bounds_sphere; // xyz = world bounding sphere center of shadow-casting LocalVolume3Ds, w = radius
};

layout(set = 1, binding = 1, std140) uniform ImplementationDataBlock {
	ImplementationData data;
}
implementation_data_block;

#define implementation_data implementation_data_block.data

struct InstanceData {
	mat3x4 transform;
	vec4 compressed_aabb_position_pad; // Only .xyz is used. .w is padding.
	vec3 compressed_aabb_size_pad; // Only .xyz is used. .w is padding.
	uint material_feedback_index; // Index into the material feedback buffer.
	vec4 uv_scale;
	uint flags;
	uint instance_uniforms_ofs; //base offset in global buffer for instance variables
	uint gi_offset; //GI information when using lightmapping (VCT or lightmap index)
	uint layer_mask;
	mat3x4 prev_transform;
	vec4 lightmap_uv_scale;
#ifdef USE_DOUBLE_PRECISION
	vec4 model_precision;
	vec4 prev_model_precision;
#endif
};

layout(set = 1, binding = 2, std430) buffer restrict readonly InstanceDataBuffer {
	InstanceData data[];
}
instances;

#ifdef USE_RADIANCE_OCTMAP_ARRAY

layout(set = 1, binding = 3) uniform texture2DArray radiance_octmap;

#else

layout(set = 1, binding = 3) uniform texture2D radiance_octmap;

#endif

layout(set = 1, binding = 4) uniform texture2DArray reflection_atlas;

layout(set = 1, binding = 5) uniform texture2D shadow_atlas;

layout(set = 1, binding = 6) uniform texture2D directional_shadow_atlas;

layout(set = 1, binding = 7) uniform texture2DArray lightmap_textures[MAX_LIGHTMAP_TEXTURES * 2];

layout(set = 1, binding = 8) uniform texture3D voxel_gi_textures[MAX_VOXEL_GI_INSTANCES];

layout(set = 1, binding = 9, std430) buffer restrict readonly ClusterBuffer {
	uint data[];
}
cluster_buffer;

layout(set = 1, binding = 10) uniform sampler decal_sampler;

layout(set = 1, binding = 11) uniform sampler light_projector_sampler;

layout(set = 1, binding = 12 + 0) uniform sampler SAMPLER_NEAREST_CLAMP;
layout(set = 1, binding = 12 + 1) uniform sampler SAMPLER_LINEAR_CLAMP;
layout(set = 1, binding = 12 + 2) uniform sampler SAMPLER_NEAREST_WITH_MIPMAPS_CLAMP;
layout(set = 1, binding = 12 + 3) uniform sampler SAMPLER_LINEAR_WITH_MIPMAPS_CLAMP;
layout(set = 1, binding = 12 + 4) uniform sampler SAMPLER_NEAREST_WITH_MIPMAPS_ANISOTROPIC_CLAMP;
layout(set = 1, binding = 12 + 5) uniform sampler SAMPLER_LINEAR_WITH_MIPMAPS_ANISOTROPIC_CLAMP;
layout(set = 1, binding = 12 + 6) uniform sampler SAMPLER_NEAREST_REPEAT;
layout(set = 1, binding = 12 + 7) uniform sampler SAMPLER_LINEAR_REPEAT;
layout(set = 1, binding = 12 + 8) uniform sampler SAMPLER_NEAREST_WITH_MIPMAPS_REPEAT;
layout(set = 1, binding = 12 + 9) uniform sampler SAMPLER_LINEAR_WITH_MIPMAPS_REPEAT;
layout(set = 1, binding = 12 + 10) uniform sampler SAMPLER_NEAREST_WITH_MIPMAPS_ANISOTROPIC_REPEAT;
layout(set = 1, binding = 12 + 11) uniform sampler SAMPLER_LINEAR_WITH_MIPMAPS_ANISOTROPIC_REPEAT;

#ifdef MODE_RENDER_SDF

layout(r16ui, set = 1, binding = 24) uniform restrict writeonly uimage3D albedo_volume_grid;
layout(r32ui, set = 1, binding = 25) uniform restrict uimage3D emission_grid;
layout(r32ui, set = 1, binding = 26) uniform restrict uimage3D emission_aniso_grid;
layout(r32ui, set = 1, binding = 27) uniform restrict uimage3D geom_normal_bits;

//still need to be present for shaders that use it, so remap them to something
#define depth_buffer shadow_atlas
#define color_buffer shadow_atlas
#define normal_roughness_buffer shadow_atlas

#define multiviewSampler sampler2D
#else

#ifdef USE_MULTIVIEW
layout(set = 1, binding = 24) uniform texture2DArray depth_buffer;
layout(set = 1, binding = 25) uniform texture2DArray color_buffer;
layout(set = 1, binding = 26) uniform texture2DArray normal_roughness_buffer;
layout(set = 1, binding = 27) uniform texture2DArray ao_buffer;
layout(set = 1, binding = 28) uniform texture2DArray ambient_buffer;
layout(set = 1, binding = 29) uniform texture2DArray reflection_buffer;
layout(set = 1, binding = 40) uniform texture2DArray ambient_reflection_blend_buffer;
#define multiviewSampler sampler2DArray
#else // USE_MULTIVIEW
layout(set = 1, binding = 24) uniform texture2D depth_buffer;
layout(set = 1, binding = 25) uniform texture2D color_buffer;
layout(set = 1, binding = 26) uniform texture2D normal_roughness_buffer;
layout(set = 1, binding = 27) uniform texture2D ao_buffer;
layout(set = 1, binding = 28) uniform texture2D ambient_buffer;
layout(set = 1, binding = 29) uniform texture2D reflection_buffer;
layout(set = 1, binding = 40) uniform texture2D ambient_reflection_blend_buffer;
#define multiviewSampler sampler2D
#endif
layout(set = 1, binding = 30) uniform texture2DArray hddagi_lightprobe_specular;
layout(set = 1, binding = 31) uniform texture2DArray hddagi_lightprobe_diffuse;
layout(set = 1, binding = 32) uniform texture3D hddagi_occlusion[2];

struct VoxelGIData {
	mat4 xform; // 64 - 64

	vec3 bounds; // 12 - 76
	float dynamic_range; // 4 - 80

	float bias; // 4 - 84
	float normal_bias; // 4 - 88
	bool blend_ambient; // 4 - 92
	uint mipmaps; // 4 - 96

	vec3 octree_size; // 12 - 108
	float exposure_normalization; // 4 - 112
};

layout(set = 1, binding = 33, std140) uniform VoxelGIs {
	VoxelGIData data[MAX_VOXEL_GI_INSTANCES];
}
voxel_gi_instances;

layout(set = 1, binding = 34) uniform texture3D volumetric_fog_texture;

#ifdef USE_MULTIVIEW
layout(set = 1, binding = 35) uniform texture2DArray ssil_buffer;
layout(set = 1, binding = 36) uniform texture2DArray ssr_buffer;
layout(set = 1, binding = 37) uniform texture2DArray ssr_mip_level_buffer;
layout(set = 1, binding = 38) uniform texture2DArray sscs_buffer;
layout(set = 1, binding = 41) uniform texture2DArray transparent_ssr_depth_buffer;
layout(set = 1, binding = 42) uniform texture2DArray rt_shadow_buffer;
layout(set = 1, binding = 43) uniform texture2DArray rt_reflection_buffer;
layout(set = 1, binding = 44) uniform texture2DArray rt_reflection_transparent_depth_buffer;
#else
layout(set = 1, binding = 35) uniform texture2D ssil_buffer;
layout(set = 1, binding = 36) uniform texture2D ssr_buffer;
layout(set = 1, binding = 37) uniform texture2D ssr_mip_level_buffer;
layout(set = 1, binding = 38) uniform texture2DArray sscs_buffer;
layout(set = 1, binding = 41) uniform texture2D transparent_ssr_depth_buffer;
layout(set = 1, binding = 42) uniform texture2DArray rt_shadow_buffer;
layout(set = 1, binding = 43) uniform texture2D rt_reflection_buffer;
layout(set = 1, binding = 44) uniform texture2D rt_reflection_transparent_depth_buffer;
#endif // USE_MULTIVIEW

layout(set = 1, binding = 45) uniform texture2D cloud_shadow_map;
layout(set = 1, binding = 46) uniform texture3D cloud_vol_shadow_map;
layout(set = 1, binding = 47) uniform texture2D cloud_trans_color_tex;
layout(set = 1, binding = 48) uniform texture2D cloud_trans_depth_tex;

float sample_cloud_shadow(vec3 world_pos, vec3 world_light_dir) {
	float total_shadow = 1.0;

	// 1. High-altitude sky cloud 2D shadow map.
	float raw_inv_size = implementation_data.cloud_shadow_bounds.z;
	if (raw_inv_size != 0.0 && dot(world_light_dir, implementation_data.cloud_shadow_light_dir_ceiling.xyz) >= 0.92) {
		float cloud_floor = implementation_data.cloud_shadow_bounds.w;
		float cloud_ceiling = implementation_data.cloud_shadow_light_dir_ceiling.w;
		if (world_pos.y < cloud_ceiling) {
			float dy = max(implementation_data.cloud_shadow_light_dir_ceiling.y, 0.12);
			float t_plane = (cloud_floor - world_pos.y) / dy;
			vec2 hit_xz = world_pos.xz + implementation_data.cloud_shadow_light_dir_ceiling.xz * t_plane;
			bool use_pcf = raw_inv_size < 0.0;
			float inv_size = abs(raw_inv_size);
			vec2 uv = (hit_xz - implementation_data.cloud_shadow_bounds.xy) * inv_size + 0.5;
			if (all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0)))) {
				float s_sky;
				if (use_pcf) {
					vec2 ofs = vec2(0.85) / vec2(textureSize(sampler2D(cloud_shadow_map, SAMPLER_LINEAR_CLAMP), 0));
					s_sky = 0.25 * (textureLod(sampler2D(cloud_shadow_map, SAMPLER_LINEAR_CLAMP), uv + vec2(-ofs.x, -ofs.y), 0.0).r +
										   textureLod(sampler2D(cloud_shadow_map, SAMPLER_LINEAR_CLAMP), uv + vec2(ofs.x, -ofs.y), 0.0).r +
										   textureLod(sampler2D(cloud_shadow_map, SAMPLER_LINEAR_CLAMP), uv + vec2(-ofs.x, ofs.y), 0.0).r +
										   textureLod(sampler2D(cloud_shadow_map, SAMPLER_LINEAR_CLAMP), uv + vec2(ofs.x, ofs.y), 0.0).r);
				} else {
					s_sky = textureLod(sampler2D(cloud_shadow_map, SAMPLER_LINEAR_CLAMP), uv, 0.0).r;
				}
				float alt_fade = smoothstep(cloud_floor, cloud_ceiling, world_pos.y);
				total_shadow *= mix(s_sky, 1.0, alt_fade);
			}
		}
	}

	// 2. Ground-level LocalVolume3D dedicated 3D height-sliced shadow volume (hardware trilinear, zero upward projection).
	float vol_inv_size = implementation_data.cloud_vol_shadow_bounds.z;
	if (vol_inv_size > 0.0 && dot(world_light_dir, implementation_data.cloud_vol_shadow_light_dir_max_y.xyz) >= 0.92) {
		float vol_min_y = implementation_data.cloud_vol_shadow_bounds.w;
		float vol_max_y = implementation_data.cloud_vol_shadow_light_dir_max_y.w;
		if (world_pos.y < vol_max_y) {
			float dy = max(implementation_data.cloud_vol_shadow_light_dir_max_y.y, 0.12);
			float t_ref = (vol_min_y - world_pos.y) / dy;
			vec2 ref_xz = world_pos.xz + implementation_data.cloud_vol_shadow_light_dir_max_y.xz * t_ref;
			vec2 vuv = (ref_xz - implementation_data.cloud_vol_shadow_bounds.xy) * vol_inv_size + 0.5;
			if (all(greaterThanEqual(vuv, vec2(0.0))) && all(lessThanEqual(vuv, vec2(1.0)))) {
				float y_span = max(vol_max_y - vol_min_y, 1.0);
				float vw = clamp((world_pos.y - vol_min_y) / y_span, 0.0, 1.0);
				float s_vol = textureLod(sampler3D(cloud_vol_shadow_map, SAMPLER_LINEAR_CLAMP), vec3(vuv, vw), 0.0).r;
				float inv_slices = 1.0 / max(float(textureSize(sampler3D(cloud_vol_shadow_map, SAMPLER_LINEAR_CLAMP), 0).z), 1.0);
				float top_fade = smoothstep(vol_max_y - y_span * inv_slices, vol_max_y, world_pos.y);
				total_shadow *= mix(s_vol, 1.0, top_fade);
			}
		}
	}

	return total_shadow;
}

#define CLUSTERED_LOCAL_VOL_SHADOWS_SUPPORTED

struct LocalVolShadowGPU {
	vec4 inv_xform_row0; // world-to-local row 0 (xyz = basis row 0, w = tx)
	vec4 inv_xform_row1; // world-to-local row 1 (xyz = basis row 1, w = ty)
	vec4 inv_xform_row2; // world-to-local row 2 (xyz = basis row 2, w = tz)
	vec4 half_size_shape; // xyz = half_size, w = shape (0=BOX, 1=ELLIPSOID, 2=CYLINDER)
	vec4 density_cov_fade_blend; // x = density, y = coverage, z = edge_fade, w = blend_mode (0=ADD, 1=SUBTRACT)
	vec4 albedo_scale; // rgb = linear albedo, w = noise_scale
	vec4 wind_detail_shadow; // xy = wind_offset, z = detail_erosion, w = shadow_strength (0 = no shadow)
	vec4 shadow_optical; // x = shadow_softness, y = absorption, z = anisotropy, w = emission_threshold
	vec4 emission_rgb_energy; // rgb = linear emission * energy, w = emission_energy
	vec4 custom_params; // x = material_slot (-1 = procedural, 0..7 = baked FogMaterial), y = receive_shadow (0/1), zw = reserved
};

layout(set = 1, binding = 49, std430) restrict readonly buffer LocalVolShadowBuffer {
	LocalVolShadowGPU data[];
}
local_vol_shadows;

layout(set = 1, binding = 50) uniform texture3D local_vol_shape_tex;
layout(set = 1, binding = 51) uniform texture3D local_vol_custom_ad[8];

vec3 lvs_to_local_pos(LocalVolShadowGPU v, vec3 p) {
	return vec3(
			dot(v.inv_xform_row0.xyz, p) + v.inv_xform_row0.w,
			dot(v.inv_xform_row1.xyz, p) + v.inv_xform_row1.w,
			dot(v.inv_xform_row2.xyz, p) + v.inv_xform_row2.w);
}

vec3 lvs_to_local_dir(LocalVolShadowGPU v, vec3 d) {
	return vec3(
			dot(v.inv_xform_row0.xyz, d),
			dot(v.inv_xform_row1.xyz, d),
			dot(v.inv_xform_row2.xyz, d));
}

bool lvs_intersect_box(vec3 local_ro, vec3 local_rd, vec3 half_size, out float t0, out float t1) {
	vec3 inv_d = 1.0 / mix(local_rd, vec3(1e-6), lessThan(abs(local_rd), vec3(1e-6)));
	vec3 t_a = (-half_size - local_ro) * inv_d;
	vec3 t_b = (half_size - local_ro) * inv_d;
	vec3 t_min = min(t_a, t_b);
	vec3 t_max = max(t_a, t_b);
	t0 = max(t_min.x, max(t_min.y, t_min.z));
	t1 = min(t_max.x, min(t_max.y, t_max.z));
	return t1 > t0;
}

float lvs_shape_weight(vec3 local_p, vec3 half_size, float shape, float edge_fade) {
	vec3 q = local_p / max(half_size, vec3(0.05));
	float inside;
	if (shape < 0.5) {
		vec3 d = 1.0 - abs(q);
		inside = min(d.x, min(d.y, d.z));
	} else if (shape < 1.5) {
		inside = 1.0 - length(q);
	} else {
		inside = min(1.0 - length(q.xz), 1.0 - abs(q.y));
	}
	return smoothstep(0.0, max(edge_fade, 0.01), inside);
}

float lvs_remap(float v, float lo1, float hi1, float lo2, float hi2) {
	return lo2 + (v - lo1) * (hi2 - lo2) / max(hi1 - lo1, 1e-6);
}

float lvs_sample_custom_d(int slot, vec3 uvw) {
	switch (slot) {
		case 0:
			return textureLod(sampler3D(local_vol_custom_ad[0], SAMPLER_LINEAR_CLAMP), uvw, 0.0).a;
		case 1:
			return textureLod(sampler3D(local_vol_custom_ad[1], SAMPLER_LINEAR_CLAMP), uvw, 0.0).a;
		case 2:
			return textureLod(sampler3D(local_vol_custom_ad[2], SAMPLER_LINEAR_CLAMP), uvw, 0.0).a;
		case 3:
			return textureLod(sampler3D(local_vol_custom_ad[3], SAMPLER_LINEAR_CLAMP), uvw, 0.0).a;
		case 4:
			return textureLod(sampler3D(local_vol_custom_ad[4], SAMPLER_LINEAR_CLAMP), uvw, 0.0).a;
		case 5:
			return textureLod(sampler3D(local_vol_custom_ad[5], SAMPLER_LINEAR_CLAMP), uvw, 0.0).a;
		case 6:
			return textureLod(sampler3D(local_vol_custom_ad[6], SAMPLER_LINEAR_CLAMP), uvw, 0.0).a;
		default:
			return textureLod(sampler3D(local_vol_custom_ad[7], SAMPLER_LINEAR_CLAMP), uvw, 0.0).a;
	}
}

float lvs_eval_volume_density_local(LocalVolShadowGPU v, vec3 world_pos, vec3 lp) {
	float str = v.wind_detail_shadow.w;
	if (str <= 0.001) {
		return 0.0;
	}
	vec3 half_size = v.half_size_shape.xyz;
	bool is_sub = (v.density_cov_fade_blend.w > 0.5);
	float vol_dens = v.density_cov_fade_blend.x;
	int mat_slot = int(round(v.custom_params.x));
	if (mat_slot >= 0 && mat_slot < 8) {
		vec3 uvw = clamp(lp / max(half_size * 2.0, vec3(0.1)) + 0.5, vec3(0.0), vec3(1.0));
		float d = max(lvs_sample_custom_d(mat_slot, uvw), 0.0);
		if (is_sub) {
			return d * max(vol_dens, 0.05) * 4.0;
		}
		float vol_abs = max(v.shadow_optical.y, 0.05);
		return d * max(vol_dens, 0.01) * vol_abs * str * 2.53;
	}
	float softness = clamp(v.shadow_optical.x, 0.0, 1.0);
	float fade = mix(v.density_cov_fade_blend.z, max(v.density_cov_fade_blend.z, 0.65), softness);
	float shape_w = lvs_shape_weight(lp, half_size, v.half_size_shape.w, fade);
	if (shape_w <= 0.001) {
		return 0.0;
	}
	if (is_sub) {
		return shape_w * max(vol_dens, 0.05) * 4.0;
	}
	float cov = v.density_cov_fade_blend.y;
	float n_scale = max(v.albedo_scale.w, 0.05);
	vec3 wpos = vec3(world_pos.x - v.wind_detail_shadow.x, world_pos.y, world_pos.z - v.wind_detail_shadow.y);
	vec4 shape_s = textureLod(sampler3D(local_vol_shape_tex, SAMPLER_LINEAR_REPEAT), wpos / (24.0 * n_scale), 0.0);
	float low_fbm = shape_s.g * 0.625 + shape_s.b * 0.25 + shape_s.a * 0.125;
	float base_c = lvs_remap(shape_s.r, -(1.0 - low_fbm) * 0.85, 1.0, 0.0, 1.0) * shape_w;
	float d = clamp(lvs_remap(base_c, 1.0 - cov, 1.0, 0.0, 1.0), 0.0, 1.0);
	float penumbra = mix(d, d * shape_w, softness);
	float vol_abs = max(v.shadow_optical.y, 0.05);
	return penumbra * vol_dens * vol_abs * str * 2.53;
}

float lvs_eval_volume_density(LocalVolShadowGPU v, vec3 world_pos) {
	vec3 lp = lvs_to_local_pos(v, world_pos);
	if (any(greaterThan(abs(lp), v.half_size_shape.xyz))) {
		return 0.0;
	}
	return lvs_eval_volume_density_local(v, world_pos, lp);
}

float sample_local_volume_shadow(vec3 world_pos, vec3 light_world_pos, float step_jitter) {
	int vol_count = min(int(implementation_data.cloud_trans_params.y + 0.5), 32);
	if (vol_count <= 0) {
		return 1.0;
	}
	vec3 seg = light_world_pos - world_pos;
	float seg_len = length(seg);
	if (seg_len <= 0.01) {
		return 1.0;
	}
	vec3 rd = seg / seg_len;
	// Fast segment-vs-merged-bounding-sphere early-out before touching the SSBO.
	vec4 bsphere = implementation_data.local_vol_shadow_bounds_sphere;
	if (bsphere.w > 0.0) {
		vec3 to_center = bsphere.xyz - world_pos;
		float proj = clamp(dot(to_center, rd), 0.0, seg_len);
		vec3 closest = to_center - rd * proj;
		if (dot(closest, closest) > bsphere.w * bsphere.w) {
			return 1.0;
		}
	}
	float t_hi_limit = seg_len - 0.005;

	uint hit_mask = 0u;
	uint sub_mask = 0u;
	float t_min = t_hi_limit;
	float t_max = 0.005;

	for (int i = 0; i < vol_count; i++) {
		LocalVolShadowGPU v = local_vol_shadows.data[i];
		if (v.wind_detail_shadow.w <= 0.001) {
			continue;
		}
		vec3 lro = lvs_to_local_pos(v, world_pos);
		vec3 lrd = lvs_to_local_dir(v, rd);
		float t0, t1;
		if (!lvs_intersect_box(lro, lrd, v.half_size_shape.xyz, t0, t1)) {
			continue;
		}
		t0 = max(t0, 0.005);
		t1 = min(t1, t_hi_limit);
		if (t1 <= t0 + 0.001) {
			continue;
		}
		if (v.density_cov_fade_blend.w > 0.5) {
			sub_mask |= (1u << uint(i));
		} else {
			hit_mask |= (1u << uint(i));
			t_min = min(t_min, t0);
			t_max = max(t_max, t1);
		}
	}

	if (hit_mask == 0u || t_max <= t_min + 0.001) {
		return 1.0;
	}

	float od = 0.0;
	if (sub_mask == 0u) {
		uint hm = hit_mask;
		while (hm != 0u) {
			int idx = findLSB(hm);
			hm &= hm - 1u;
			LocalVolShadowGPU v = local_vol_shadows.data[idx];
			vec3 lro = lvs_to_local_pos(v, world_pos);
			vec3 lrd = lvs_to_local_dir(v, rd);
			float t0, t1;
			if (!lvs_intersect_box(lro, lrd, v.half_size_shape.xyz, t0, t1)) {
				continue;
			}
			t0 = max(t0, 0.005);
			t1 = min(t1, t_hi_limit);
			float span = t1 - t0;
			if (span <= 0.001) {
				continue;
			}
			int steps = clamp(int(ceil(span * 1.25)), 8, 12);
			float ds = span / float(steps);
			for (int s = 0; s < steps; s++) {
				float t = t0 + (float(s) + step_jitter) * ds;
				od += lvs_eval_volume_density_local(v, world_pos + rd * t, lro + lrd * t) * ds;
				if (od > 5.5) {
					return exp(-od);
				}
			}
		}
	} else {
		float span = t_max - t_min;
		int steps = clamp(int(ceil(span * 1.5)), 10, 14);
		float ds = span / float(steps);
		for (int s = 0; s < steps; s++) {
			float t = t_min + (float(s) + step_jitter) * ds;
			vec3 p = world_pos + rd * t;
			float add_d = 0.0;
			float sub_d = 0.0;
			uint hm = hit_mask;
			while (hm != 0u) {
				int idx = findLSB(hm);
				hm &= hm - 1u;
				add_d += lvs_eval_volume_density(local_vol_shadows.data[idx], p);
			}
			uint sm = sub_mask;
			while (sm != 0u) {
				int idx = findLSB(sm);
				sm &= sm - 1u;
				sub_d += lvs_eval_volume_density(local_vol_shadows.data[idx], p);
			}
			od += max(add_d - sub_d, 0.0) * ds;
			if (od > 5.5) {
				break;
			}
		}
	}

	return exp(-od);
}

#endif

vec4 normal_roughness_compatibility(vec4 p_normal_roughness) {
	float roughness = p_normal_roughness.w;
	if (roughness > 0.5) {
		roughness = 1.0 - roughness;
	}
	roughness /= (127.0 / 255.0);
	return vec4(normalize(p_normal_roughness.xyz * 2.0 - 1.0) * 0.5 + 0.5, roughness);
}

// https://google.github.io/filament/Filament.html#toc5.3.4.7
// Note: We have an inverted Y-axis in the DFG; therefore, the roughness value must be inverted.
vec2 prefiltered_dfg(float lod, float NoV) {
	return textureLod(sampler2D(dfg, SAMPLER_LINEAR_CLAMP), vec2(NoV, 1.0 - lod), 0.0).rg;
}

// Compute multiscatter compensation
// https://google.github.io/filament/Filament.html#listing_energycompensationimpl
vec3 get_energy_compensation(vec3 f0, float env) {
	return 1.0 + f0 * (1.0 / env - 1.0);
}

#ifdef TEXTURE_STREAMING
// Texture streaming material feedback buffer access
layout(set = 1, binding = 39, std430) buffer restrict MaterialFeedbackBuffer {
	uint data[];
}
material_feedback;
#endif

/* Set 2 Skeleton & Instancing (can change per item) */

layout(set = 2, binding = 0, std430) restrict readonly buffer Transforms {
	vec4 data[];
}
transforms;

/* Set 3 User Material */
