/**************************************************************************/
/*  rendering_server_types.h                                              */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE      */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#pragma once

#include "core/io/image.h"
#include "core/math/aabb.h"
#include "core/math/color.h"
#include "core/math/rect2.h"
#include "core/math/rect2i.h"
#include "core/math/transform_3d.h"
#include "core/math/vector2.h"
#include "core/math/vector3.h"
#include "core/math/vector4.h"
#include "core/string/ustring.h"
#include "core/templates/rid.h"
#include "core/templates/vector.h"
#include "servers/rendering/rendering_server_enums.h"

#include <cstdint>

template <typename T>
class Vector;

namespace RenderingServerTypes {

/* TEXTURE API */

typedef void (*TextureDetectCallback)(void *);
typedef void (*TextureDetectRoughnessCallback)(void *, const String &, RSE::TextureDetectRoughnessChannel);

struct TextureInfo {
	RID texture;
	uint32_t width;
	uint32_t height;
	uint32_t depth;
	Image::Format format;
	int64_t bytes;
	String path;
	RSE::TextureType type;
};

/* SHADER API */

struct ShaderNativeSourceCode {
	struct Version {
		struct Stage {
			String name;
			String code;
		};
		Vector<Stage> stages;
	};
	Vector<Version> versions;
};

/* MESH API */

struct SurfaceData {
	RSE::PrimitiveType primitive = RSE::PRIMITIVE_MAX;

	uint64_t format = RSE::ARRAY_FLAG_FORMAT_CURRENT_VERSION;
	Vector<uint8_t> vertex_data; // Vertex, Normal, Tangent (change with skinning, blendshape).
	Vector<uint8_t> attribute_data; // Color, UV, UV2, Custom0-3.
	Vector<uint8_t> skin_data; // Bone index, Bone weight.
	uint32_t vertex_count = 0;
	Vector<uint8_t> index_data;
	uint32_t index_count = 0;

	AABB aabb;
	struct LOD {
		float edge_length = 0.0f;
		Vector<uint8_t> index_data;
	};
	Vector<LOD> lods;
	Vector<AABB> bone_aabbs;

	// Transforms used in runtime bone AABBs compute.
	// Since bone AABBs is saved in Mesh space, but bones is in Skeleton space.
	Transform3D mesh_to_skeleton_xform;

	Vector<uint8_t> blend_shape_data;

	Vector4 uv_scale;

	RID material;
};

struct MeshInfo {
	RID mesh;
	String path;
	uint32_t vertex_buffer_size = 0;
	uint32_t attribute_buffer_size = 0;
	uint32_t skin_buffer_size = 0;
	uint32_t index_buffer_size = 0;
	uint32_t blend_shape_buffer_size = 0;
	uint32_t lod_index_buffers_size = 0;
	uint64_t vertex_count = 0;
};

/* STATUS INFORMATION */

struct FrameProfileArea {
	String name;
	double gpu_msec;
	double cpu_msec;
};

/* COMPOSITOR */

struct BlitToScreen {
	RID render_target;
	Rect2 src_rect = Rect2(0.0, 0.0, 1.0, 1.0);
	Rect2i dst_rect;

	struct {
		bool use_layer = false;
		uint32_t layer = 0;
	} multi_view;

	struct {
		//lens distorted parameters for VR
		bool apply = false;
		Vector2 eye_center;
		float k1 = 0.0;
		float k2 = 0.0;

		float upscale = 1.0;
		float aspect_ratio = 1.0;
	} lens_distortion;
};

/* BACKGROUND */

// Helper for RSE::SplashStretchMode, put here for convenience.
inline Rect2 get_splash_stretched_screen_rect(const Size2 &p_image_size, const Size2 &p_window_size, RSE::SplashStretchMode p_stretch_mode) {
	Size2 imgsize = p_image_size;
	Rect2 screenrect;
	switch (p_stretch_mode) {
		case RSE::SPLASH_STRETCH_MODE_DISABLED: {
			screenrect.size = imgsize;
			screenrect.position = ((p_window_size - screenrect.size) / 2.0).floor();
		} break;
		case RSE::SPLASH_STRETCH_MODE_KEEP: {
			if (p_window_size.width > p_window_size.height) {
				// Scale horizontally.
				screenrect.size.y = p_window_size.height;
				screenrect.size.x = imgsize.width * p_window_size.height / imgsize.height;
				screenrect.position.x = (p_window_size.width - screenrect.size.x) / 2;
			} else {
				// Scale vertically.
				screenrect.size.x = p_window_size.width;
				screenrect.size.y = imgsize.height * p_window_size.width / imgsize.width;
				screenrect.position.y = (p_window_size.height - screenrect.size.y) / 2;
			}
		} break;
		case RSE::SPLASH_STRETCH_MODE_KEEP_WIDTH: {
			// Scale vertically.
			screenrect.size.x = p_window_size.width;
			screenrect.size.y = imgsize.height * p_window_size.width / imgsize.width;
			screenrect.position.y = (p_window_size.height - screenrect.size.y) / 2;
		} break;
		case RSE::SPLASH_STRETCH_MODE_KEEP_HEIGHT: {
			// Scale horizontally.
			screenrect.size.y = p_window_size.height;
			screenrect.size.x = imgsize.width * p_window_size.height / imgsize.height;
			screenrect.position.x = (p_window_size.width - screenrect.size.x) / 2;
		} break;
		case RSE::SPLASH_STRETCH_MODE_COVER: {
			double window_aspect = (double)p_window_size.width / p_window_size.height;
			double img_aspect = imgsize.width / imgsize.height;

			if (window_aspect > img_aspect) {
				// Scale vertically.
				screenrect.size.x = p_window_size.width;
				screenrect.size.y = imgsize.height * p_window_size.width / imgsize.width;
				screenrect.position.y = (p_window_size.height - screenrect.size.y) / 2;
			} else {
				// Scale horizontally.
				screenrect.size.y = p_window_size.height;
				screenrect.size.x = imgsize.width * p_window_size.height / imgsize.height;
				screenrect.position.x = (p_window_size.width - screenrect.size.x) / 2;
			}
		} break;
		case RSE::SPLASH_STRETCH_MODE_IGNORE: {
			screenrect.size.x = p_window_size.width;
			screenrect.size.y = p_window_size.height;
		} break;
	}
	return screenrect;
}

/* RENDERING METHOD */

struct RenderInfo {
	int info[RSE::VIEWPORT_RENDER_INFO_TYPE_MAX][RSE::VIEWPORT_RENDER_INFO_MAX] = {};
};

/* VOLUMETRIC CLOUD & LOCAL VOLUME */

struct VolumetricCloudParams {
	bool enabled = true;
	int render_mode = 1; // 0 = SKY_BAKED, 1 = VOLUMETRIC

	float coverage = 0.54f;
	float density = 0.22f;
	float sharpness = 0.72f;
	float cloud_floor = 1500.0f;
	float cloud_ceiling = 7500.0f;
	float cloud_scale = 1.0f;
	float weather_noise_scale = 48000.0f;
	float shape_noise_scale = 7500.0f;
	float detail_noise_scale = 1200.0f;
	float vertical_noise_detail = 1.0f;

	float detail_erosion = 0.42f;
	float detail_inversion_height = 2.0f;
	float coverage_density_influence = 0.25f;
	float curl_strength = 0.45f;
	float cloud_type_influence = 0.25f;
	float cloud_type_scale = 0.41f;
	float cloud_type_bias = 0.0f;
	float cloud_type_contrast = 1.5f;

	bool weather_map_as_mask = false;
	float weather_map_world_size = 32000.0f;

	float light_absorption = 1.15f;
	float powder_strength = 0.65f;
	float anisotropy = 0.60f;
	float back_anisotropy = -0.25f;
	int multi_scatter_octaves = 3;
	float ambient_occlusion_strength = 0.65f;
	float silver_lining_intensity = 0.55f;
	Color ambient_color = Color(0.58f, 0.68f, 0.85f, 1.0f);
	float ambient_sky_affect = 0.85f;
	float aerial_perspective_distance = 65000.0f;
	bool sky_ibl_enabled = true;
	float sky_reflection_affect = 1.0f;
	float sky_ambient_affect = 0.30f;

	Vector2 wind_direction = Vector2(1.0f, 0.3f);
	float wind_speed = 25.0f;
	float detail_wind_speed = 8.0f;

	bool cast_shadows = true;
	int shadow_map_size = 512;
	float shadow_coverage_radius = 16000.0f;
	float shadow_strength = 0.85f;
	bool shadow_pcf_filter = true;
	bool god_rays_enabled = true;
	float god_rays_intensity = 0.35f;
	float god_rays_density = 0.40f;
	float god_rays_max_distance = 16000.0f;
	float god_rays_threshold = 0.08f;
	float god_rays_shadow_darkening = 0.35f;

	int resolution_scale = 0; // 0 = Half, 1 = Quarter, 2 = Eighth
	bool checkerboard_rendering = false;
	int max_steps = 64;
	int light_steps = 6;
	float temporal_blend = 0.92f;
	float spatial_denoise_strength = 0.65f;
	int sky_baked_resolution = 768;
	int sky_baked_update_frames = 64;

	RID weather_map;
	RID height_profile_1;
	RID height_profile_2;
	RID shape_noise;
	RID detail_noise;
};

struct LocalVolumeParams {
	int shape = 1; // 0 = BOX, 1 = ELLIPSOID, 2 = CYLINDER
	int blend_mode = 0; // 0 = ADD, 1 = SUBTRACT
	Vector3 size = Vector3(40.0f, 15.0f, 40.0f);
	float edge_fade = 0.35f;
	float density = 0.06f;
	float coverage = 0.70f;
	float noise_scale = 1.0f;
	float detail_erosion = 0.35f;
	Color albedo_color = Color(1.0f, 1.0f, 1.0f, 1.0f);
	float absorption = 1.0f;
	float anisotropy = 0.60f;
	Color emission_color = Color(1.0f, 0.42f, 0.08f, 1.0f);
	float emission_energy = 0.0f;
	float emission_threshold = 0.45f;
	Vector2 wind_direction = Vector2(1.0f, 0.0f);
	float wind_speed = 2.0f;
	bool cast_shadow = true;
	bool receive_shadow = true;
	bool receive_gi = true;
	float shadow_strength = 0.85f;
	float shadow_softness = 0.45f;
	RID material;
	int bake_resolution = 64;
};

} // namespace RenderingServerTypes
