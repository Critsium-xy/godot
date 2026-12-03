/**************************************************************************/
/*  dlss.cpp                                                              */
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

#include "dlss.h"

#ifdef STREAMLINE_ENABLED

#include "core/os/os.h"
#include "core/templates/hash_set.h"
#include "drivers/streamline/streamline_context.h"
#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

// Texture layout/state constants (avoid including Vulkan/D3D12 headers here).
// These must match the layout the render graph leaves each resource in, which is
// derived from the CallbackResource usage declared in upscale():
// TEXTURE_SAMPLE -> SHADER_READ_ONLY_OPTIMAL, STORAGE_IMAGE_READ_WRITE -> GENERAL.
static constexpr uint64_t DLSS_VK_IMAGE_LAYOUT_SHADER_READ_ONLY = 5;
static constexpr uint64_t DLSS_VK_IMAGE_LAYOUT_GENERAL = 1;
// D3D12_BARRIER_LAYOUT_SHADER_RESOURCE maps to D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE (0x40 | 0x80 = 0xC0).
static constexpr uint64_t DLSS_D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE = 0xC0;
static constexpr uint64_t DLSS_D3D12_RESOURCE_STATE_UNORDERED_ACCESS = 0x8;
static constexpr float DLSS_OPTIMAL_MODE_MAX_DISTANCE = 1000000.0f;

namespace RendererRD {

class DLSSContextInner : public DLSSContext {
public:
	sl::ViewportHandle viewport;
	sl::Constants constants;
	sl::DLSSOptions current_dlss_options;
	sl::DLSSOptimalSettings current_optimal_settings;
	sl::DLSSDOptions current_dlss_d_options; // DLSS Ray Reconstruction.
	bool first_frame = true;
	bool used_dlss_sr = false;
	bool used_dlss_rr = false;
	bool last_use_dlss_rr = false;

	DLSSContextInner();
	virtual ~DLSSContextInner();

	// Picks the DLSS quality mode whose optimal render resolution is closest to the
	// resolution the viewport is already configured for, so that the 3D scaling set
	// on the viewport stays authoritative.
	sl::DLSSMode find_optimal_mode(uint32_t p_output_width, uint32_t p_output_height, uint32_t p_desired_width, uint32_t p_desired_height, sl::DLSSOptimalSettings &r_optimal_settings) {
		if (StreamlineContext::get().slDLSSGetOptimalSettings == nullptr) {
			return sl::DLSSMode::eOff;
		}

		const sl::DLSSMode modes[] = { sl::DLSSMode::eDLAA, sl::DLSSMode::eMaxQuality, sl::DLSSMode::eBalanced, sl::DLSSMode::eMaxPerformance, sl::DLSSMode::eUltraPerformance };
		constexpr size_t mode_count = sizeof(modes) / sizeof(modes[0]);

		sl::DLSSOptimalSettings settings[mode_count];
		bool valid_settings[mode_count];
		Vector2 distance[mode_count];
		memset(valid_settings, 0, sizeof(valid_settings));

		for (size_t i = 0; i < mode_count; i++) {
			sl::DLSSOptions dlss_options = {};
			dlss_options.outputWidth = p_output_width;
			dlss_options.outputHeight = p_output_height;
			dlss_options.mode = modes[i];

			if (StreamlineContext::get().slDLSSGetOptimalSettings(dlss_options, settings[i]) != sl::Result::eOk) {
				continue;
			}

			const sl::DLSSOptimalSettings &optimal_settings = settings[i];
			if (p_desired_width >= optimal_settings.renderWidthMin &&
					p_desired_width <= optimal_settings.renderWidthMax &&
					p_desired_height >= optimal_settings.renderHeightMin &&
					p_desired_height <= optimal_settings.renderHeightMax) {
				valid_settings[i] = true;
				distance[i] = Vector2(Math::abs((float)optimal_settings.optimalRenderWidth - (float)p_desired_width), Math::abs((float)optimal_settings.optimalRenderHeight - (float)p_desired_height));
			}
		}

		// Now select the closest match.
		Vector2 closest_distance(DLSS_OPTIMAL_MODE_MAX_DISTANCE, DLSS_OPTIMAL_MODE_MAX_DISTANCE);
		int closest_distance_match = -1;
		for (size_t i = 0; i < mode_count; i++) {
			if (valid_settings[i] && distance[i].length_squared() < closest_distance.length_squared()) {
				closest_distance_match = i;
				closest_distance = distance[i];
			}
		}

		if (closest_distance_match != -1) {
			r_optimal_settings = settings[closest_distance_match];
			return modes[closest_distance_match];
		}

		// Every DLSS quality mode only accepts render resolutions inside its own range, and
		// those ranges do not cover arbitrarily small scaling factors. Report the ranges so
		// the usable range is discoverable, and let the caller fall back to another upscaler.
		if (OS::get_singleton()->is_stdout_verbose()) {
			for (size_t i = 0; i < mode_count; i++) {
				print_line(vformat("DLSS mode %d accepts render resolutions from %dx%d to %dx%d.", int(modes[i]),
						settings[i].renderWidthMin, settings[i].renderHeightMin, settings[i].renderWidthMax, settings[i].renderHeightMax));
			}
		}
		WARN_PRINT_ONCE(vformat("No DLSS quality mode covers a render resolution of %dx%d for a %dx%d output; the 3D scaling factor is outside the range DLSS supports. Falling back to FSR2. Run with --verbose to see the supported ranges.",
				p_desired_width, p_desired_height, p_output_width, p_output_height));
		return sl::DLSSMode::eOff;
	}
};

} // namespace RendererRD

// Number of GPU frames to wait after retiring a Streamline viewport before
// calling slFreeResources() and recycling the handle. Must exceed the max
// in-flight frame count (RenderingDevice frame_count <= 3 plus swapchain queue).
static constexpr uint64_t DLSS_RETIRE_FRAME_DELAY = 6;

struct DLSSRetiredViewport {
	sl::ViewportHandle viewport;
	bool used_sr = false;
	bool used_rr = false;
	uint64_t retire_frame = 0;
};

static Vector<unsigned int> g_dlss_free_viewport_indices;
static Vector<DLSSRetiredViewport> g_retired_dlss_viewports;
static unsigned int g_dlss_viewport_index = 1;
static HashSet<DLSSContextInner *> g_live_dlss_contexts;
static HashSet<DLSSEffect *> g_live_dlss_effects;

static sl::ViewportHandle _dlss_allocate_viewport_handle() {
	if (g_dlss_free_viewport_indices.is_empty()) {
		g_dlss_free_viewport_indices.push_back(g_dlss_viewport_index++);
	}
	unsigned int idx = g_dlss_free_viewport_indices[g_dlss_free_viewport_indices.size() - 1];
	g_dlss_free_viewport_indices.remove_at(g_dlss_free_viewport_indices.size() - 1);
	return sl::ViewportHandle(idx);
}

static void _dlss_retire_viewport_handle(sl::ViewportHandle p_viewport, bool p_used_sr, bool p_used_rr) {
	bool disable_dlssg = false;
	{
		MutexLock lock(StreamlineContext::get().state_mutex);
		disable_dlssg = (StreamlineContext::get().dlssg_viewport == p_viewport);
	}
	if (disable_dlssg) {
		StreamlineContext::get().dlssg_disable();
	}
	if (!p_used_sr && !p_used_rr) {
		// Never evaluated on the GPU; safe to recycle immediately.
		g_dlss_free_viewport_indices.push_back((unsigned int)p_viewport);
		return;
	}
	// Defer slFreeResources + viewport handle recycling until in-flight GPU command buffers finish.
	DLSSRetiredViewport rv;
	rv.viewport = p_viewport;
	rv.used_sr = p_used_sr;
	rv.used_rr = p_used_rr;
	rv.retire_frame = RD::get_singleton() ? RD::get_singleton()->get_frames_drawn() : 0;
	g_retired_dlss_viewports.push_back(rv);
}

static void _dlss_process_retired_viewports(bool p_force_free_all = false) {
	StreamlineContext &sl_ctx = StreamlineContext::get();
	const uint64_t current_frame = RD::get_singleton() ? RD::get_singleton()->get_frames_drawn() : 0;
	for (int i = g_retired_dlss_viewports.size() - 1; i >= 0; i--) {
		DLSSRetiredViewport &rv = g_retired_dlss_viewports.write[i];
		if (!p_force_free_all && current_frame < rv.retire_frame + DLSS_RETIRE_FRAME_DELAY) {
			continue;
		}
		if (sl_ctx.slFreeResources != nullptr) {
			if (rv.used_rr) {
				sl_ctx.slFreeResources(sl::kFeatureDLSS_RR, rv.viewport);
			}
			if (rv.used_sr) {
				sl_ctx.slFreeResources(sl::kFeatureDLSS, rv.viewport);
			}
		}
		g_dlss_free_viewport_indices.push_back((unsigned int)rv.viewport);
		g_retired_dlss_viewports.remove_at(i);
	}
}

struct DLSSPendingUpscale {
	DLSSEffect *effect = nullptr;
	DLSSContextInner *context = nullptr;
	DLSSContext::Parameters params;
};

DLSSContextInner::DLSSContextInner() {
	viewport = _dlss_allocate_viewport_handle();
	g_live_dlss_contexts.insert(this);
}

DLSSContextInner::~DLSSContextInner() {
	g_live_dlss_contexts.erase(this);
	_dlss_retire_viewport_handle(viewport, used_dlss_sr, used_dlss_rr);
}

DLSSEffect::DLSSEffect() {
	g_live_dlss_effects.insert(this);
	Vector<String> modes;
	modes.push_back("\n");
	shaders.mvec_decode_shader.initialize(modes, "");
	shaders.mvec_decode_version = shaders.mvec_decode_shader.version_create();
	shaders.mvec_decode_pipeline = RD::get_singleton()->compute_pipeline_create(shaders.mvec_decode_shader.version_get_shader(shaders.mvec_decode_version, 0));
}

DLSSEffect::~DLSSEffect() {
	_dlss_process_retired_viewports(true);
	g_live_dlss_effects.erase(this);
	shaders.mvec_decode_shader.version_free(shaders.mvec_decode_version);
}

DLSSContext *DLSSEffect::create_context(Size2i p_internal_size, Size2i p_target_size) {
	_dlss_process_retired_viewports(false);
	DLSSContextInner *context = memnew(RendererRD::DLSSContextInner);

	context->current_dlss_options.mode = context->find_optimal_mode(p_target_size.width, p_target_size.height, p_internal_size.width, p_internal_size.height, context->current_optimal_settings);
	context->current_dlss_options.outputWidth = p_target_size.width;
	context->current_dlss_options.outputHeight = p_target_size.height;

	context->is_d3d12 = (RD::get_singleton()->get_device_api_name().to_lower() == "d3d12");

	print_verbose(vformat("DLSS: context %dx%d -> %dx%d, quality mode %d, adapter support %s.",
			p_internal_size.width, p_internal_size.height, p_target_size.width, p_target_size.height,
			int(context->current_dlss_options.mode),
			StreamlineContext::get().streamline_capabilities.dlss_available ? "yes" : "no"));

	return context;
}

static sl::float4x4 sl_make_identity_matrix() {
	sl::float4x4 ret;
	ret.setRow(0, sl::float4(1.0f, 0.0f, 0.0f, 0.0f));
	ret.setRow(1, sl::float4(0.0f, 1.0f, 0.0f, 0.0f));
	ret.setRow(2, sl::float4(0.0f, 0.0f, 1.0f, 0.0f));
	ret.setRow(3, sl::float4(0.0f, 0.0f, 0.0f, 1.0f));
	return ret;
}

// Streamline uses row-vector multiplication (v_out = v_in * M, translation in row[3]),
// whereas Godot Projection uses column-vector multiplication (v_out = M * v_in, translation
// in columns[3]). Mapping each Godot column directly to a Streamline row yields M^T.
static sl::float4x4 sl_convert_matrix(const Projection &p_mtx) {
	sl::float4x4 ret;
	for (int i = 0; i < 4; i++) {
		ret.setRow(i, sl::float4(p_mtx.columns[i].x, p_mtx.columns[i].y, p_mtx.columns[i].z, p_mtx.columns[i].w));
	}
	return ret;
}

static sl::float3 sl_convert_vector(const Vector3 &p_vec) {
	return sl::float3(p_vec.x, p_vec.y, p_vec.z);
}

void DLSSEffect::upscale(const DLSSContext::Parameters &p_params) {
	DLSSContextInner *context = (DLSSContextInner *)p_params.context;
	ERR_FAIL_NULL(context);

	_dlss_process_retired_viewports(false);

	// Warm-up frames. The temporal history is not usable yet.
	if (context->delay > 0) {
		--context->delay;
		return;
	}

	// If neither DLSS SR nor DLSS-RR is loaded, escape early.
	if (StreamlineContext::get().slDLSSSetOptions == nullptr && StreamlineContext::get().slDLSSDSetOptions == nullptr) {
		return;
	}

	// No frame token yet (first draw before the main loop started).
	if (StreamlineContext::get().render_token == nullptr) {
		return;
	}

	context->last_parameters = p_params;
	context->last_effect = this;

	// DLSS requires every texel of the motion vector buffer to be valid, but the
	// raster engine leaves static geometry marked as invalid. Derive those from depth
	// unless the caller (e.g. Path Tracing) already populated every pixel.
	if (!p_params.skip_mvec_decode) {
		RD::get_singleton()->draw_command_begin_label("Decode Invalid Motion Vectors");

		UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
		ERR_FAIL_NULL(uniform_set_cache);

		RD::Uniform u_velocity_image(RD::UNIFORM_TYPE_IMAGE, 0, p_params.velocity);
		RD::Uniform u_depth_texture(RD::UNIFORM_TYPE_TEXTURE, 0, p_params.depth);

		RID shader = shaders.mvec_decode_shader.version_get_shader(shaders.mvec_decode_version, 0);
		ERR_FAIL_COND(shader.is_null());

		RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();

		RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, shaders.mvec_decode_pipeline);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 0, u_velocity_image), 0);
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set_cache->get_cache(shader, 1, u_depth_texture), 1);

		RD::TextureFormat texture_format = RD::get_singleton()->texture_get_format(p_params.velocity);

		float push_constants[20];
		push_constants[0] = texture_format.width;
		push_constants[1] = texture_format.height;
		push_constants[2] = 0.0f;
		push_constants[3] = 0.0f;
		RendererRD::MaterialStorage::store_camera(p_params.reprojection, push_constants + 4);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, push_constants, sizeof(push_constants));

		RD::get_singleton()->compute_list_dispatch_threads(compute_list, texture_format.width, texture_format.height, 1);
		RD::get_singleton()->compute_list_add_barrier(compute_list);

		RD::get_singleton()->compute_list_end();
		RD::get_singleton()->draw_command_end_label();
	}

	// Inject DLSS into the render graph. The output is written by DLSS, so it has to be
	// declared read-write: that both makes the graph order the following passes after us
	// and leaves the texture in the general layout DLSS needs to write into.
	RD::CallbackResource res[9];
	int num_resources = 0;
	res[num_resources].rid = p_params.color;
	res[num_resources++].usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
	res[num_resources].rid = p_params.depth;
	res[num_resources++].usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
	res[num_resources].rid = p_params.velocity;
	res[num_resources++].usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
	if (p_params.dlss_rr) {
		for (RID guide : { p_params.dlss_rr_diffuse_albedo, p_params.dlss_rr_specular_albedo, p_params.dlss_rr_normal_roughness, p_params.dlss_rr_specular_hit_dist }) {
			if (guide.is_valid()) {
				res[num_resources].rid = guide;
				res[num_resources++].usage = RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
			}
		}
	}
	res[num_resources].rid = p_params.output;
	res[num_resources++].usage = RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE;

	DLSSPendingUpscale *pending = memnew(DLSSPendingUpscale);
	pending->effect = this;
	pending->context = context;
	pending->params = p_params;
	RD::get_singleton()->driver_callback_add((RDD::DriverCallback)DLSSEffect::_upscale_internal_graph_callback, pending, VectorView<RD::CallbackResource>(res, num_resources));
}

void DLSSEffect::_upscale_internal(RDD::CommandBufferID p_cmd_buffer, const DLSSContext::Parameters &p_params) {
	DLSSContextInner *context = (DLSSContextInner *)p_params.context;
	if (context == nullptr || StreamlineContext::get().render_token == nullptr) {
		return;
	}

	RD *rd = RD::get_singleton();
	if (!rd->texture_is_valid(p_params.color) ||
			!rd->texture_is_valid(p_params.output) ||
			!rd->texture_is_valid(p_params.depth) ||
			!rd->texture_is_valid(p_params.velocity)) {
		return;
	}

	void *native_cmdlist = rd->get_device_driver()->command_buffer_get_native_handle(p_cmd_buffer);

	// Helper for tagging resources.
	auto assign_resource = [context, rd](sl::Resource *r_resources, sl::ResourceTag *r_resource_tags, int &r_num_resources, RID p_texture, sl::BufferType p_buffer_type, sl::ResourceLifecycle p_lifecycle, bool p_writable = false) -> bool {
		if (p_texture.is_null() || !rd->texture_is_valid(p_texture)) {
			return false;
		}

		RD::TextureFormat texture_format = rd->texture_get_format(p_texture);
		uint64_t texture_image = rd->get_driver_resource(RD::DriverResource::DRIVER_RESOURCE_TEXTURE, p_texture);
		uint64_t texture_view = rd->get_driver_resource(RD::DriverResource::DRIVER_RESOURCE_TEXTURE_VIEW, p_texture);
		uint64_t texture_device_memory = rd->get_driver_resource(RD::DriverResource::DRIVER_RESOURCE_TEXTURE_DEVICE_MEMORY, p_texture);
		uint64_t texture_native_format = rd->get_driver_resource(RD::DriverResource::DRIVER_RESOURCE_TEXTURE_DATA_FORMAT, p_texture);
		uint64_t texture_usage_flags = rd->get_driver_resource(RD::DriverResource::DRIVER_RESOURCE_TEXTURE_USAGE_FLAGS, p_texture);

		if (texture_image == 0 || (!context->is_d3d12 && texture_view == 0)) {
			return false;
		}

		uint64_t texture_state;
		if (context->is_d3d12) {
			texture_state = p_writable ? DLSS_D3D12_RESOURCE_STATE_UNORDERED_ACCESS : DLSS_D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
		} else {
			texture_state = p_writable ? DLSS_VK_IMAGE_LAYOUT_GENERAL : DLSS_VK_IMAGE_LAYOUT_SHADER_READ_ONLY;
		}

		sl::Resource &destination_resource = r_resources[r_num_resources];
		if (context->is_d3d12) {
			destination_resource = sl::Resource(sl::ResourceType::eTex2d, (void *)texture_image, texture_state);
		} else {
			destination_resource = sl::Resource(sl::ResourceType::eTex2d, (void *)texture_image, (void *)texture_device_memory, (void *)texture_view, texture_state);
		}
		destination_resource.width = texture_format.width;
		destination_resource.height = texture_format.height;
		destination_resource.nativeFormat = texture_native_format;
		destination_resource.arrayLayers = texture_format.array_layers;
		destination_resource.flags = 0;
		destination_resource.mipLevels = texture_format.mipmaps;
		destination_resource.usage = texture_usage_flags;

		r_resource_tags[r_num_resources] = sl::ResourceTag(r_resources + r_num_resources, p_buffer_type, p_lifecycle, nullptr);
		++r_num_resources;
		return true;
	};

	auto set_tags = [context, native_cmdlist](const sl::ResourceTag *p_tags, uint32_t p_count) -> sl::Result {
		StreamlineContext &sl_ctx = StreamlineContext::get();
		if (sl_ctx.use_frame_based_tagging && sl_ctx.slSetTagForFrame != nullptr) {
			return sl_ctx.slSetTagForFrame(*sl_ctx.render_token, context->viewport, p_tags, p_count, native_cmdlist);
		}
		if (sl_ctx.slSetTag != nullptr) {
			return sl_ctx.slSetTag(context->viewport, p_tags, p_count, native_cmdlist);
		}
		return sl::Result::eErrorMissingOrInvalidAPI;
	};

	// Ray Reconstruction denoises and upscales in one step, replacing plain super
	// resolution. It is only possible when the caller supplied valid guide buffers.
	const bool guides_valid = rd->texture_is_valid(p_params.dlss_rr_diffuse_albedo) &&
			rd->texture_is_valid(p_params.dlss_rr_specular_albedo) &&
			rd->texture_is_valid(p_params.dlss_rr_normal_roughness) &&
			rd->texture_is_valid(p_params.dlss_rr_specular_hit_dist);
	const bool use_dlss_rr = p_params.dlss_rr && guides_valid &&
			StreamlineContext::get().slDLSSDSetOptions != nullptr &&
			StreamlineContext::get().streamline_capabilities.dlss_rr_available;

	// Build and validate all native resource handles before mutating context or Streamline state.
	sl::Resource resources[9];
	sl::ResourceTag resource_tags[9];
	int num_resources = 0;
	if (!assign_resource(resources, resource_tags, num_resources, p_params.color, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilPresent) ||
			!assign_resource(resources, resource_tags, num_resources, p_params.output, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilPresent, true) ||
			!assign_resource(resources, resource_tags, num_resources, p_params.depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent) ||
			!assign_resource(resources, resource_tags, num_resources, p_params.velocity, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilPresent)) {
		return;
	}
	if (use_dlss_rr) {
		if (!assign_resource(resources, resource_tags, num_resources, p_params.dlss_rr_diffuse_albedo, sl::kBufferTypeAlbedo, sl::ResourceLifecycle::eValidUntilPresent) ||
				!assign_resource(resources, resource_tags, num_resources, p_params.dlss_rr_specular_albedo, sl::kBufferTypeSpecularAlbedo, sl::ResourceLifecycle::eValidUntilPresent) ||
				!assign_resource(resources, resource_tags, num_resources, p_params.dlss_rr_normal_roughness, sl::kBufferTypeNormalRoughness, sl::ResourceLifecycle::eValidUntilPresent) ||
				!assign_resource(resources, resource_tags, num_resources, p_params.dlss_rr_specular_hit_dist, sl::kBufferTypeSpecularHitDistance, sl::ResourceLifecycle::eValidUntilPresent)) {
			return;
		}
	}

	const bool mode_switched = !context->first_frame && (context->last_use_dlss_rr != use_dlss_rr);
	if (mode_switched) {
		// Never call eOff on the active ViewportHandle while the previous frame's
		// slEvaluateFeature may still be in flight on the GPU: Streamline/NGX destroys
		// feature GPU resources synchronously, which triggers VK_ERROR_DEVICE_LOST.
		// Retire the old viewport handle for deferred slFreeResources and allocate a fresh one.
		_dlss_retire_viewport_handle(context->viewport, context->used_dlss_sr, context->used_dlss_rr);
		context->viewport = _dlss_allocate_viewport_handle();
		context->used_dlss_sr = false;
		context->used_dlss_rr = false;
		context->first_frame = true;
	}

	if (use_dlss_rr) {
		context->used_dlss_rr = true;
		context->current_dlss_d_options.mode = context->current_dlss_options.mode;
		context->current_dlss_d_options.outputWidth = context->current_dlss_options.outputWidth;
		context->current_dlss_d_options.outputHeight = context->current_dlss_options.outputHeight;
		context->current_dlss_d_options.colorBuffersHDR = sl::Boolean::eTrue;
		context->current_dlss_d_options.preExposure = 1.0f;
		context->current_dlss_d_options.exposureScale = MAX(0.001f, p_params.exposure_scale);
		context->current_dlss_d_options.alphaUpscalingEnabled = p_params.dlss_rr_alpha_upscaling ? sl::Boolean::eTrue : sl::Boolean::eFalse;
		context->current_dlss_d_options.normalRoughnessMode = sl::DLSSDNormalRoughnessMode::ePacked; // World normal XYZ + roughness W.

		const Transform3D view_matrix = p_params.cam_transform.affine_inverse();
		context->current_dlss_d_options.worldToCameraView = sl_convert_matrix(Projection(view_matrix));
		context->current_dlss_d_options.cameraViewToWorld = sl_convert_matrix(Projection(p_params.cam_transform));

		char dlss_preset = p_params.preset;
		if (dlss_preset == '?') {
			MutexLock lock(StreamlineContext::get().state_mutex);
			dlss_preset = StreamlineContext::get().dlss_rr_default_preset;
		}
		sl::DLSSDPreset preset = sl::DLSSDPreset::eDefault;
		if (dlss_preset >= 'D' && dlss_preset <= 'O') {
			preset = (sl::DLSSDPreset)((int)sl::DLSSDPreset::ePresetD + ((int)dlss_preset - (int)'D'));
		}
		context->current_dlss_d_options.dlaaPreset = preset;
		context->current_dlss_d_options.qualityPreset = preset;
		context->current_dlss_d_options.balancedPreset = preset;
		context->current_dlss_d_options.performancePreset = preset;
		context->current_dlss_d_options.ultraPerformancePreset = preset;

		sl::Result result = StreamlineContext::get().slDLSSDSetOptions(context->viewport, context->current_dlss_d_options);
		ERR_FAIL_COND_MSG(result != sl::Result::eOk, "Failed to call streamline slDLSSDSetOptions. Result: " + String(StreamlineContext::result_to_string(result)));
	} else if (StreamlineContext::get().slDLSSSetOptions != nullptr && StreamlineContext::get().streamline_capabilities.dlss_available) {
		context->used_dlss_sr = true;
		// The colour buffer handed to DLSS is raw, un-exposed linear HDR: tone mapping and
		// exposure are applied later in the pipeline. Godot's luminance buffer holds average
		// scene luminance, which is not the exposure multiplier DLSS expects, so rather than
		// tag a buffer with mismatched semantics we always let DLSS derive exposure itself.
		context->current_dlss_options.useAutoExposure = sl::Boolean::eTrue;
		context->current_dlss_options.colorBuffersHDR = sl::Boolean::eTrue;

		char dlss_preset = p_params.preset;
		if (dlss_preset == '?') {
			MutexLock lock(StreamlineContext::get().state_mutex);
			dlss_preset = StreamlineContext::get().dlss_default_preset;
		}

		sl::DLSSPreset preset = sl::DLSSPreset::eDefault;
		if (dlss_preset >= 'F' && dlss_preset <= 'O') {
			preset = (sl::DLSSPreset)((int)sl::DLSSPreset::ePresetF + ((int)dlss_preset - (int)'F'));
		}
		context->current_dlss_options.dlaaPreset = preset;
		context->current_dlss_options.qualityPreset = preset;
		context->current_dlss_options.balancedPreset = preset;
		context->current_dlss_options.performancePreset = preset;
		context->current_dlss_options.ultraPerformancePreset = preset;

		sl::Result result = StreamlineContext::get().slDLSSSetOptions(context->viewport, context->current_dlss_options);
		ERR_FAIL_COND_MSG(result != sl::Result::eOk, "Failed to call streamline slDLSSSetOptions. Result: " + String(StreamlineContext::result_to_string(result)));
	}

	// Set common constants.
	if (StreamlineContext::get().slSetConstants != nullptr) {
		sl::float4x4 mtx_identity = sl_make_identity_matrix();
		context->constants.cameraViewToClip = sl_convert_matrix(p_params.cam_projection); // Projection matrix (unjittered).
		context->constants.clipToCameraView = sl_convert_matrix(p_params.cam_projection.inverse()); // Projection matrix (unjittered, inverted).
		context->constants.clipToLensClip = mtx_identity; // Keep identity unless some lens distortion is applied.
		context->constants.clipToPrevClip = sl_convert_matrix(p_params.clip_to_prev_clip); // Reprojection matrix.
		context->constants.prevClipToClip = sl_convert_matrix(p_params.clip_to_prev_clip.inverse()); // Inverted reprojection matrix.

		context->constants.cameraPos = sl_convert_vector(p_params.cam_transform.get_origin());
		context->constants.cameraFwd = sl_convert_vector(-p_params.cam_transform.get_basis().get_column(2));
		context->constants.cameraUp = sl_convert_vector(p_params.cam_transform.get_basis().get_column(1));
		context->constants.cameraRight = sl_convert_vector(p_params.cam_transform.get_basis().get_column(0));

		context->constants.cameraNear = p_params.z_near;
		context->constants.cameraFar = p_params.z_far;
		context->constants.cameraFOV = p_params.cam_projection.is_orthogonal() ? 0.0f : Math::deg_to_rad(p_params.fovy);
		context->constants.cameraMotionIncluded = sl::Boolean::eTrue;
		context->constants.cameraAspectRatio = static_cast<float>(context->current_dlss_options.outputWidth) / static_cast<float>(context->current_dlss_options.outputHeight);
		context->constants.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
		context->constants.depthInverted = p_params.reverse_depth ? sl::Boolean::eTrue : sl::Boolean::eFalse;
		context->constants.motionVectors3D = sl::Boolean::eFalse;
		context->constants.motionVectorsDilated = sl::Boolean::eFalse;
		context->constants.motionVectorsJittered = sl::Boolean::eFalse;
		// Passed through unflipped. Godot applies the jitter after the Y-flip correction, so
		// taa_jitter is already in the same Y-down space DLSS expects; negating Y here was
		// measured to misalign the reconstruction by roughly half a pixel. Note this differs
		// from MetalFX, which does need the flip because Metal's origin is bottom-left.
		context->constants.jitterOffset = sl::float2(p_params.jitter.x, p_params.jitter.y);
		context->constants.mvecScale = sl::float2(1.0f, 1.0f);
		context->constants.orthographicProjection = p_params.cam_projection.is_orthogonal() ? sl::Boolean::eTrue : sl::Boolean::eFalse;
		context->constants.reset = (p_params.reset_accumulation || context->first_frame || mode_switched) ? sl::Boolean::eTrue : sl::Boolean::eFalse;
		context->first_frame = false;
		context->last_use_dlss_rr = use_dlss_rr;

		sl::Result result = StreamlineContext::get().slSetConstants(context->constants, *StreamlineContext::get().render_token, context->viewport);
		if (result == sl::Result::eErrorDuplicatedConstants) {
			// Viewport drawn twice in one frame (e.g. editor preview redraws); SL keeps the first constants.
			WARN_PRINT_ONCE("DLSS viewport drawn more than once per frame token; reusing first constants.");
		} else if (result != sl::Result::eOk) {
			ERR_FAIL_MSG("Failed to call streamline slSetConstants. Result: " + String(StreamlineContext::result_to_string(result)));
		}
	}

	// Tag resources.
	if (StreamlineContext::get().slSetTagForFrame != nullptr || StreamlineContext::get().slSetTag != nullptr) {
		sl::Result result = set_tags(resource_tags, num_resources);
		ERR_FAIL_COND_MSG(result != sl::Result::eOk, "Failed to call streamline slSetTagForFrame/slSetTag. Result: " + String(StreamlineContext::result_to_string(result)));
	}

	// Toggle DLSS Frame Generation (only enabled in game mode).
	if (StreamlineContext::get().slDLSSGSetOptions != nullptr && StreamlineContext::get().is_game && StreamlineContext::get().streamline_capabilities.dlss_g_available) {
		sl::DLSSGOptions dlss_g_options{};
		bool want_activate_dlssg = p_params.dlss_g;
		sl::ViewportHandle current_dlssg_vp = sl::ViewportHandle(-1);
		bool can_activate_dlssg = false;
		{
			MutexLock lock(StreamlineContext::get().state_mutex);
			current_dlssg_vp = StreamlineContext::get().dlssg_viewport;
			can_activate_dlssg = (StreamlineContext::get().dlssg_delay == 0);
		}

		// DLSS-G presents magenta frames unless Reflex is running alongside it, so it needs both
		// Reflex and PCL (which provides the latency markers Reflex consumes) to be available.
		if (want_activate_dlssg && !(StreamlineContext::get().streamline_capabilities.reflex_available && StreamlineContext::get().streamline_capabilities.pcl_available)) {
			WARN_PRINT_ONCE("DLSS Frame Generation was requested but Reflex is not available on this system. Frame generation requires Reflex and has been disabled.");
			want_activate_dlssg = false;
		}

		// Disable previous DLSS-G context if needed (either this viewport turned it off, or a new viewport took over).
		if (current_dlssg_vp != sl::ViewportHandle(-1) && ((!want_activate_dlssg && current_dlssg_vp == context->viewport) || (want_activate_dlssg && current_dlssg_vp != context->viewport))) {
			print_verbose("Disabling DLSS Frame Generation on viewport: " + itos((unsigned int)current_dlssg_vp));
			dlss_g_options.mode = sl::DLSSGMode::eOff;
			sl::Result result = StreamlineContext::get().slDLSSGSetOptions(current_dlssg_vp, dlss_g_options);
			ERR_FAIL_COND_MSG(result != sl::Result::eOk, "Failed to call streamline slDLSSGSetOptions. Result: " + String(StreamlineContext::result_to_string(result)));

			{
				MutexLock lock(StreamlineContext::get().state_mutex);
				StreamlineContext::get().dlssg_viewport = sl::ViewportHandle(-1);
				StreamlineContext::get().dlssg_last_status = 0;
			}
			current_dlssg_vp = sl::ViewportHandle(-1);
		}

		// Keep Reflex enabled whenever this viewport requests DLSS-G OR another viewport is currently running DLSS-G.
		StreamlineContext::get().reflex_set_required_by_dlssg(want_activate_dlssg || current_dlssg_vp != sl::ViewportHandle(-1));

		// Wait for Reflex to be running before starting frame generation, otherwise the first
		// frames are presented as magenta. This costs at most one frame.
		can_activate_dlssg = can_activate_dlssg && StreamlineContext::get().reflex_is_running();

		// Enable new DLSS-G context if needed.
		if (can_activate_dlssg && want_activate_dlssg && current_dlssg_vp != context->viewport) {
			print_verbose("Enabling DLSS Frame Generation on viewport: " + itos((unsigned int)context->viewport));

			dlss_g_options.mode = sl::DLSSGMode::eOn;
			dlss_g_options.numFramesToGenerate = 1;
			sl::Result result = StreamlineContext::get().slDLSSGSetOptions(context->viewport, dlss_g_options);
			ERR_FAIL_COND_MSG(result != sl::Result::eOk, "Failed to call streamline slDLSSGSetOptions. Result: " + String(StreamlineContext::result_to_string(result)));

			{
				MutexLock lock(StreamlineContext::get().state_mutex);
				StreamlineContext::get().dlssg_viewport = context->viewport;
			}
			current_dlssg_vp = context->viewport;
		}

		// Report why frame generation is failing instead of silently presenting magenta frames.
		if (current_dlssg_vp == context->viewport) {
			StreamlineContext::get().dlssg_report_status(context->viewport);
		}
	}

	// Evaluate DLSS Ray Reconstruction, or plain Super Resolution when no guide buffers exist.
	if (context->current_dlss_options.mode != sl::DLSSMode::eOff) {
		const sl::BaseStructure *inputs[] = { &context->viewport };
		if (use_dlss_rr) {
			sl::Result result = StreamlineContext::get().slEvaluateFeature(sl::kFeatureDLSS_RR, *StreamlineContext::get().render_token, inputs, 1, native_cmdlist);
			ERR_FAIL_COND_MSG(result != sl::Result::eOk, "Failed to call streamline slEvaluateFeature for DLSS Ray Reconstruction. Result: " + String(StreamlineContext::result_to_string(result)));
		} else if (StreamlineContext::get().streamline_capabilities.dlss_available) {
			sl::Result result = StreamlineContext::get().slEvaluateFeature(sl::kFeatureDLSS, *StreamlineContext::get().render_token, inputs, 1, native_cmdlist);
			ERR_FAIL_COND_MSG(result != sl::Result::eOk, "Failed to call streamline slEvaluateFeature for DLSS Super Resolution. Result: " + String(StreamlineContext::result_to_string(result)));
		}
	}

	// Optional post-upscale sharpening through NIS (linear HDR input/output).
	if (p_params.sharpness > 0.001f && StreamlineContext::get().slNISSetOptions != nullptr && StreamlineContext::get().streamline_capabilities.nis_available) {
		{ // Set NIS settings.
			sl::NISOptions options;
			options.hdrMode = sl::NISHDR::eLinear;
			options.mode = sl::NISMode::eSharpen;
			options.sharpness = p_params.sharpness;
			StreamlineContext::get().slNISSetOptions(context->viewport, options);
		}

		{ // Tag NIS buffers.
			sl::Resource resources[2];
			sl::ResourceTag resource_tags[2];
			int num_resources = 0;

			// NIS sharpens the upscaled texture in place, which the graph left in the general layout.
			assign_resource(resources, resource_tags, num_resources, p_params.output, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eOnlyValidNow, true);
			assign_resource(resources, resource_tags, num_resources, p_params.output, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilPresent, true);

			sl::Result result = set_tags(resource_tags, num_resources);
			ERR_FAIL_COND_MSG(result != sl::Result::eOk, "Failed to call streamline slSetTagForFrame/slSetTag for NIS. Result: " + String(StreamlineContext::result_to_string(result)));
		}

		{ // Evaluate NIS.
			const sl::BaseStructure *inputs[] = { &context->viewport };
			sl::Result result = StreamlineContext::get().slEvaluateFeature(sl::kFeatureNIS, *StreamlineContext::get().render_token, inputs, 1, native_cmdlist);
			ERR_FAIL_COND_MSG(result != sl::Result::eOk, "Failed to call streamline slEvaluateFeature for NIS. Result: " + String(StreamlineContext::result_to_string(result)));
		}

		// Restore kBufferTypeScalingInputColor to the pre-upscale color buffer so DLSS-G sees valid tags until Present.
		{
			sl::Resource resources[1];
			sl::ResourceTag resource_tags[1];
			int num_resources = 0;
			assign_resource(resources, resource_tags, num_resources, p_params.color, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilPresent);
			set_tags(resource_tags, num_resources);
		}
	}
}

void DLSSEffect::_upscale_internal_graph_callback(RenderingDeviceDriver *p_driver, RDD::CommandBufferID p_command_buffer, void *p_userdata) {
	DLSSPendingUpscale *pending = (DLSSPendingUpscale *)p_userdata;
	if (pending != nullptr) {
		if (g_live_dlss_effects.has(pending->effect) && g_live_dlss_contexts.has(pending->context)) {
			pending->effect->_upscale_internal(p_command_buffer, pending->params);
		}
		memdelete(pending);
	}
}

bool DLSSEffect::is_context_valid(DLSSContext *p_context) {
	_dlss_process_retired_viewports(false);
	DLSSContextInner *context = (DLSSContextInner *)p_context;
	if (context == nullptr) {
		WARN_PRINT_ONCE("DLSS unavailable: no context was created.");
		return false;
	}
	if (context->current_dlss_options.mode == sl::DLSSMode::eOff) {
		return false; // Already reported in detail by find_optimal_mode().
	}
	// The adapter or the Streamline plugin set may not support DLSS at all. Without this
	// check the caller would keep applying temporal jitter that nothing ever resolves.
	if (!StreamlineContext::get().streamline_capabilities.dlss_available) {
		WARN_PRINT_ONCE("DLSS unavailable: Streamline reports the adapter does not support it. Falling back to FSR2.");
		return false;
	}
	if (StreamlineContext::get().slEvaluateFeature == nullptr ||
			(StreamlineContext::get().slSetTagForFrame == nullptr && StreamlineContext::get().slSetTag == nullptr)) {
		WARN_PRINT_ONCE("DLSS unavailable: the Streamline interposer did not provide slEvaluateFeature/slSetTagForFrame. Falling back to FSR2.");
		return false;
	}
	return true;
}

bool DLSSEffect::is_ready(DLSSContext *p_context) {
	if (!is_context_valid(p_context)) {
		return false;
	}
	if (((DLSSContextInner *)p_context)->delay > 0) {
		return false; // Still warming up.
	}
	if (StreamlineContext::get().render_token == nullptr) {
		return false; // No frame token yet (pre-main-loop draw).
	}
	return true;
}

bool DLSSEffect::is_dlss_rr_supported() const {
	return StreamlineContext::get().streamline_capabilities.dlss_rr_available &&
			StreamlineContext::get().slDLSSDSetOptions != nullptr &&
			StreamlineContext::get().slEvaluateFeature != nullptr &&
			(StreamlineContext::get().slSetTagForFrame != nullptr || StreamlineContext::get().slSetTag != nullptr);
}

#else // !STREAMLINE_ENABLED

using namespace RendererRD;

DLSSEffect::DLSSEffect() {}
DLSSEffect::~DLSSEffect() {}

DLSSContext *DLSSEffect::create_context(Size2i p_internal_size, Size2i p_target_size) {
	return nullptr;
}

void DLSSEffect::upscale(const DLSSContext::Parameters &p_params) {}

bool DLSSEffect::is_context_valid(DLSSContext *p_context) {
	return false;
}

bool DLSSEffect::is_ready(DLSSContext *p_context) {
	return false;
}

bool DLSSEffect::is_dlss_rr_supported() const {
	return false;
}

void DLSSEffect::_upscale_internal(RDD::CommandBufferID p_cmd_buffer, const DLSSContext::Parameters &p_params) {}
void DLSSEffect::_upscale_internal_graph_callback(RenderingDeviceDriver *p_driver, RDD::CommandBufferID p_command_buffer, void *p_userdata) {}

#endif // STREAMLINE_ENABLED
