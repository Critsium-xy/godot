#include "nekosr.h"

#include "core/config/project_settings.h"
#include "servers/rendering/renderer_compositor.h"
#include "servers/rendering/rendering_server_globals.h"
#include "servers/rendering/renderer_rd/effects/copy_effects.h"
#include "servers/rendering/renderer_rd/storage_rd/render_data_rd.h"

namespace RendererRD {

#if defined(VULKAN_ENABLED) || defined(D3D12_ENABLED)
static nekosr::Mode nekosr_mode() {
	int mode = GLOBAL_GET("rendering/scaling_3d/nekosr_mode");
	return mode >= 0 && mode <= int(nekosr::QUALITY) ? static_cast<nekosr::Mode>(mode) : nekosr::ECHO;
}

// Small zoom and clip-plane changes are already covered by reprojection.
// Treat an abrupt focal length or off-axis shift as a camera cut.
static bool nekosr_projection_cut(const Projection &p_current, const Projection &p_previous) {
	for (int axis = 0; axis < 2; axis++) {
		const real_t current = Math::abs(p_current[axis][axis]);
		const real_t previous = Math::abs(p_previous[axis][axis]);
		if (MAX(current, previous) > 1.25 * MIN(current, previous) ||
				Math::abs(p_current[2][axis] - p_previous[2][axis]) > 0.5) {
			return true;
		}
	}
	return false;
}
#endif

NekoSR::~NekoSR() {
#if defined(VULKAN_ENABLED) || defined(D3D12_ENABLED)
	nekosr::destroy(context);
	if (native_bytes > 0) {
		RD::get_singleton()->remove_external_buffer_memory(native_bytes);
	}
#endif
}

bool NekoSR::supported(const RenderDataRD *p_data) {
	const Ref<RenderSceneBuffersRD> &rb = p_data->render_buffers;
	const Size2i size = rb->get_internal_size();
	const Size2i target = rb->get_target_size();
	const auto *camera = p_data->scene_data;
	if (rb->get_view_count() != 1 ||
			!((camera->cam_orthogonal || camera->z_near > 0) && camera->z_far > camera->z_near) ||
			size.x <= 0 || size.y <= 0 || size.x > target.x || size.y > target.y ||
			rb->get_base_data_format() != RD::DATA_FORMAT_R16G16B16A16_SFLOAT ||
			!rb->get_can_be_storage()) {
		return false;
	}
	if (p_data->render_region.has_area() && p_data->render_region != Rect2i(Point2i(), size)) {
		return false;
	}
#if defined(VULKAN_ENABLED) || defined(D3D12_ENABLED)
	const String api = RD::get_singleton()->get_device_api_name();
#endif
#ifdef VULKAN_ENABLED
	if (api == "Vulkan") {
		return true;
	}
#endif
#ifdef D3D12_ENABLED
	if (api == "D3D12") {
		return true;
	}
#endif
	return false;
}

void NekoSR::timestamp(bool p_start) const {
	if (!timing_prefix.is_empty()) {
		RD::get_singleton()->capture_timestamp(timing_prefix + (p_start ? "resolve begin" : "resolve end"));
	}
}

void NekoSR::prepare(Ref<NekoSR> &r_view, const RenderDataRD *p_data, CopyEffects *p_copy, bool p_pt) {
	const Ref<RenderSceneBuffersRD> &rb = p_data->render_buffers;
	auto &stats = rb->nekosr;
	stats.active = false;
	stats.effective_mode = -1;
	stats.resolve_ms = 0;
	stats.snapshot_ms = 0;
	if (r_view.is_valid()) {
		r_view->prepared = false;
		r_view->opaque = RID();
	}
	if (!supported(p_data)) {
		return;
	}
#if defined(VULKAN_ENABLED) || defined(D3D12_ENABLED)
	RD *rd = RD::get_singleton();
	const Size2i size = rb->get_internal_size();
	const Size2i target = rb->get_target_size();
	const Size2i reserve = Size2i((Vector2(target) * stats.max_scale).ceil()).min(target);
	const Size2i required = size.max(reserve);
	// The in-flight job owns the old context. Never resize buffers under it.
	if (r_view.is_null() || r_view->output_size != target ||
			r_view->capacity.x < required.x || r_view->capacity.y < required.y ||
			(r_view->failed && r_view->capacity != required)) {
		Ref<NekoSR> next;
		next.instantiate();
		next->dx = rd->get_device_api_name() == "D3D12";
		next->capacity = required;
		next->output_size = target;
		const nekosr::Config config = {
			rd->get_driver_resource(RD::DRIVER_RESOURCE_LOGICAL_DEVICE),
			rd->get_driver_resource(RD::DRIVER_RESOURCE_PHYSICAL_DEVICE),
			uint32_t(required.x), uint32_t(required.y), uint32_t(target.x), uint32_t(target.y), rd->get_frame_delay(), next->dx
		};
		next->context = nekosr::create(config);
		next->failed = !next->context;
		if (next->context) {
			next->native_bytes = nekosr::allocated_bytes(next->context);
			rd->add_external_buffer_memory(next->native_bytes);
			stats.allocations++;
			stats.pipeline_builds += nekosr::built_pipelines(next->context) ? 1 : 0;
			print_verbose(vformat("NekoSR: %s HDR %s -> %s, %d slots", rd->get_device_api_name(), required, target, config.slots));
		}
		r_view = next;
		stats.native_bytes = next->native_bytes;
		stats.capacity = next->capacity;
	}
	if (r_view->failed) {
		return;
	}

	// Timestamps are asynchronous. Measure snapshot and resolve separately
	// so unrelated transparent draws are excluded from the upscaler cost.
	r_view->timing_prefix = String();
	if (stats.measure) {
		const String prefix = "NekoSR " + itos(rb->get_render_target().get_id()) + " ";
		r_view->timing_prefix = prefix;
		uint64_t snapshot_begin = 0;
		uint64_t resolve_begin = 0;
		for (uint32_t i = 0; i < rd->get_captured_timestamps_count(); i++) {
			const String name = rd->get_captured_timestamp_name(i);
			if (!name.begins_with(prefix)) {
				continue;
			}
			const uint64_t ns = rd->get_captured_timestamp_gpu_time(i);
			if (name == prefix + "snapshot begin") {
				snapshot_begin = ns;
			} else if (name == prefix + "snapshot end" && snapshot_begin && ns >= snapshot_begin) {
				stats.snapshot_ms = double(ns - snapshot_begin) / 1e6;
			} else if (name == prefix + "resolve begin") {
				resolve_begin = ns;
			} else if (name == prefix + "resolve end" && resolve_begin && ns >= resolve_begin) {
				stats.resolve_ms = double(ns - resolve_begin) / 1e6;
			}
		}
	}

	r_view->mode = stats.mode < 0 ? nekosr_mode() : static_cast<nekosr::Mode>(stats.mode);
	if (r_view->mode == nekosr::LAYERS) {
		// Raster MSAA still holds the authoritative pre-transparent color.
		// PT writes directly to the single-sample scene texture.
		const bool resolve = !p_pt && rb->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED;
		r_view->opaque = rb->create_texture(SNAME("NekoSR"), SNAME("opaque"), rb->get_base_data_format(),
				RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_CAN_COPY_TO_BIT);
		if (r_view->opaque.is_null()) {
			return;
		}
		if (stats.measure) {
			rd->capture_timestamp(r_view->timing_prefix + "snapshot begin");
		}
		rd->draw_command_begin_label("NekoSR opaque snapshot");
		Error err = OK;
		if (resolve) {
			err = rd->texture_resolve_multisample(rb->get_color_msaa(0), r_view->opaque);
		} else {
			p_copy->copy_to_rect(rb->get_internal_texture(0), r_view->opaque, Rect2i(Point2i(), size));
		}
		rd->draw_command_end_label();
		if (stats.measure) {
			rd->capture_timestamp(r_view->timing_prefix + "snapshot end");
		}
		if (err != OK) {
			return;
		}
	}
	r_view->prepared = true;
#endif
}

bool NekoSR::enqueue(const RenderDataRD *p_data, RID p_motion, RID p_exposure, float p_exposure_scale, bool p_pt, double p_step, RID p_composition) {
#if defined(VULKAN_ENABLED) || defined(D3D12_ENABLED)
	RD *rd = RD::get_singleton();
	const Ref<RenderSceneBuffersRD> &rb = p_data->render_buffers;
	const Size2i size = rb->get_internal_size();
	const Size2i target = rb->get_target_size();
	const auto *cam = p_data->scene_data;
	const uint64_t frame = RSG::rasterizer->get_frame_number();
	if (!is_prepared() || p_motion.is_null() || (last_mode >= 0 && last_frame == frame)) {
		return false;
	}
	// Both the recorded job and its context survive render buffer reconfiguration.
	// Keep native handles here so RID lookup is never needed during graph execution.
	struct Job : public RefCounted {
		Ref<NekoSR> owner;
		nekosr::Frame args{};
	};
	Ref<Job> job;
	job.instantiate();
	job->owner = this;
	nekosr::Frame &args = job->args;
	args.mode = mode;
	args.stability = rb->nekosr.stability;
	RD::CallbackResource resources[7];
	int count = 0;
	auto bind = [&](RID p_texture, RD::DataFormat p_format, bool p_write = false) -> uint64_t {
		if (!rd->texture_is_valid(p_texture)) {
			return 0;
		}
		RD::TextureFormat fmt = rd->texture_get_format(p_texture);
		const Size2i expected = p_write ? target : (p_texture == p_exposure ? Size2i(1, 1) : size);
		if (fmt.array_layers != 1 || fmt.samples != RD::TEXTURE_SAMPLES_1 || fmt.width != uint32_t(expected.x) || fmt.height != uint32_t(expected.y)) {
			return 0;
		}
		if (!(fmt.usage_bits & (p_write ? RD::TEXTURE_USAGE_STORAGE_BIT : RD::TEXTURE_USAGE_SAMPLING_BIT))) {
			return 0;
		}
		if (p_format == RD::DATA_FORMAT_MAX) {
			if (fmt.format != RD::DATA_FORMAT_D32_SFLOAT_S8_UINT && fmt.format != RD::DATA_FORMAT_D24_UNORM_S8_UINT &&
					fmt.format != RD::DATA_FORMAT_R32_SFLOAT && fmt.format != RD::DATA_FORMAT_D32_SFLOAT) {
				return 0;
			}
		} else if (fmt.format != p_format) {
			return 0;
		}
		resources[count].rid = p_texture;
		resources[count++].usage = p_write ? RD::CALLBACK_RESOURCE_USAGE_STORAGE_IMAGE_READ_WRITE : RD::CALLBACK_RESOURCE_USAGE_TEXTURE_SAMPLE;
		return rd->get_driver_resource(dx ? RD::DRIVER_RESOURCE_TEXTURE : RD::DRIVER_RESOURCE_TEXTURE_VIEW, p_texture);
	};
	args.color = bind(rb->get_internal_texture(0), RD::DATA_FORMAT_R16G16B16A16_SFLOAT);
	args.depth = bind(rb->get_depth_texture(0), RD::DATA_FORMAT_MAX);
	args.motion = bind(p_motion, RD::DATA_FORMAT_R16G16_SFLOAT);
	args.output = bind(rb->get_upscaled_texture(0), RD::DATA_FORMAT_R16G16B16A16_SFLOAT, true);
	if (args.mode == nekosr::LAYERS) {
		args.opaque = bind(opaque, RD::DATA_FORMAT_R16G16B16A16_SFLOAT);
		if (!args.opaque) {
			return false;
		}
	}
	if (!args.color || !args.depth || !args.motion || !args.output || args.output == args.color || args.output == args.opaque) {
		return false;
	}
	if (p_exposure.is_valid() && Math::is_finite(p_exposure_scale) && p_exposure_scale > 0.0f) {
		args.exposure = bind(p_exposure, RD::DATA_FORMAT_R32_SFLOAT);
		args.exposure_scale = p_exposure_scale;
	}
	if (p_composition.is_valid()) {
		args.composition = bind(p_composition, RD::DATA_FORMAT_R8G8B8A8_UNORM);
	}
	args.width = size.x;
	args.height = size.y;
	args.orthogonal = cam->cam_orthogonal;
	args.transparent = p_data->transparent_bg;
	args.reactive = !args.transparent;
	// Godot sharpness is inverse, from 0 (strongest) to 2 (off).
	const float sharpness = rb->nekosr.sharpness_override < 0.0f ? rb->get_fsr_sharpness() : rb->nekosr.sharpness_override;
	args.sharpness = 0.18f * CLAMP(1.0f - sharpness * 0.5f, 0.0f, 1.0f);
	args.slot = rd->get_recording_frame_slot();
	Vector2 jitter = cam->taa_jitter * Vector2(size) * 0.5f;
	args.jitter_x = jitter.x;
	args.jitter_y = jitter.y;
	args.near_z = args.orthogonal ? MAX(0.001f, cam->z_near) : cam->z_near;
	args.far_z = args.orthogonal ? args.near_z + (cam->z_far - cam->z_near) : cam->z_far;
	args.delta_ms = float(MAX(p_step, 0.0) * 1000.0);
	// Keep history across input-size changes within the reserved capacity. Reset on cuts
	// and when returning from a fallback, without treating a readback as a new frame.
	args.reset = last_orthogonal != args.orthogonal || last_transparent != args.transparent ||
			last_external != bool(args.exposure) || last_msaa != int(rb->get_msaa_3d()) ||
			last_mode != int(args.mode) || last_pt != p_pt || last_frame + 1 != frame ||
			last_generation != rb->get_temporal_generation() || p_step > 0.25 ||
			cam->cam_transform.basis.get_column(2).dot(cam->prev_cam_transform.basis.get_column(2)) < 0.5 ||
			cam->cam_transform.origin.distance_squared_to(cam->prev_cam_transform.origin) > 100.0 ||
			nekosr_projection_cut(cam->cam_projection, cam->prev_cam_projection);
	// Reject invalid native descriptors and non-finite parameters while the
	// caller can still schedule FSR2 for this frame.
	if (!nekosr::validate(context, args)) {
		return false;
	}
	auto callback = [](RenderingDeviceDriver *p_driver, RDD::CommandBufferID p_cb, void *p_userdata) {
		Job *pending = static_cast<Job *>(p_userdata);
		NekoSR *owner = pending->owner.ptr();
		if (!nekosr::record(owner->context, pending->args, p_driver->command_buffer_get_native_handle(p_cb))) {
			owner->failed = true;
			ERR_PRINT("NekoSR: native dispatch failed. FSR2 will handle subsequent frames.");
		}
	};
	if (rd->driver_callback_add(callback, job.ptr(), VectorView<RD::CallbackResource>(resources, count)) != OK) {
		return false;
	}
	rd->retain_for_frame(job);
	if (args.reset) {
		print_verbose(vformat("NekoSR: reset mode=%d pt=%d", int(args.mode), int(p_pt)));
	}
	auto &stats = rb->nekosr;
	stats.active = true;
	stats.effective_mode = int(args.mode);
	stats.external_exposure = bool(args.exposure);
	stats.transparent = args.transparent;
	stats.orthogonal = args.orthogonal;
	stats.sharpness = args.sharpness;
	stats.dispatches++;
	stats.resets += args.reset ? 1 : 0;
	stats.texture_bytes = uint64_t(size.x) * size.y * ((rb->has_texture(SNAME("NekoSR"), SNAME("opaque")) ? 8 : 0) +
			(rb->has_texture(SNAME("NekoSR"), SNAME("motion")) ? 4 : 0) +
			(rb->has_texture(SNAME("NekoSR"), SNAME("composition")) ? 4 : 0));
	last_msaa = int(rb->get_msaa_3d());
	last_orthogonal = args.orthogonal;
	last_transparent = args.transparent;
	last_external = bool(args.exposure);
	last_mode = int(args.mode);
	last_pt = p_pt;
	last_frame = frame;
	last_generation = rb->get_temporal_generation();
	return true;
#else
	return false;
#endif
}
} // namespace RendererRD
