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
	return static_cast<nekosr::Mode>(CLAMP(mode, 0, 3));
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
#endif
}

bool NekoSR::supported(const RenderDataRD *p_data) {
	const Ref<RenderSceneBuffersRD> &rb = p_data->render_buffers;
	const Size2i size = rb->get_internal_size();
	const Size2i target = rb->get_target_size();
	const auto *camera = p_data->scene_data;
	if (rb->get_view_count() != 1 || p_data->transparent_bg || camera->cam_orthogonal ||
			!(camera->z_near > 0 && camera->z_far > camera->z_near) ||
			size.x <= 0 || size.y <= 0 || size.x > target.x || size.y > target.y ||
			rb->get_base_data_format() != RD::DATA_FORMAT_R16G16B16A16_SFLOAT ||
			!rb->get_can_be_storage()) {
		return false;
	}
	if (p_data->render_region.has_area() && p_data->render_region != Rect2i(Point2i(), size)) {
		return false;
	}
	const String api = RD::get_singleton()->get_device_api_name();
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

void NekoSR::prepare(const RenderDataRD *p_data, CopyEffects *p_copy) {
	prepared = false;
	opaque = RID();
	if (failed || !supported(p_data)) {
		return;
	}
#if defined(VULKAN_ENABLED) || defined(D3D12_ENABLED)
	RD *rd = RD::get_singleton();
	const Ref<RenderSceneBuffersRD> &rb = p_data->render_buffers;
	const Size2i size = rb->get_internal_size();
	const Size2i target = rb->get_target_size();
	if (!context) {
		dx = rd->get_device_api_name() == "D3D12";
		const nekosr::Config config = {
			rd->get_driver_resource(RD::DRIVER_RESOURCE_LOGICAL_DEVICE),
			rd->get_driver_resource(RD::DRIVER_RESOURCE_PHYSICAL_DEVICE),
			uint32_t(size.x), uint32_t(size.y), uint32_t(target.x), uint32_t(target.y), rd->get_frame_delay(), dx
		};
		context = nekosr::create(config);
		if (!context) {
			failed = true;
			return;
		}
		print_verbose(vformat("NekoSR: %s HDR %s -> %s, %d slots", rd->get_device_api_name(), size, target, config.slots));
	}

	// Read once per view. A post-transparent compositor can change project
	// settings before enqueue, when it is too late to capture the opaque scene.
	mode = nekosr_mode();
	if (mode == nekosr::LAYERS && rb->get_msaa_3d() != RSE::VIEWPORT_MSAA_DISABLED) {
		mode = nekosr::PAIR;
		WARN_PRINT_ONCE("NekoSR Layer6 uses Pair6 with MSAA enabled.");
	}
	if (mode == nekosr::LAYERS) {
		// The screen texture can predate PRE_TRANSPARENT, or not exist at all.
		opaque = rb->create_texture(SNAME("NekoSR"), SNAME("opaque"), rb->get_base_data_format(), RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_SAMPLING_BIT);
		if (opaque.is_null()) {
			return;
		}
		rd->draw_command_begin_label("NekoSR opaque snapshot");
		p_copy->copy_to_rect(rb->get_internal_texture(0), opaque, Rect2i(Point2i(), size));
		rd->draw_command_end_label();
	}
	prepared = true;
#endif
}

bool NekoSR::enqueue(const RenderDataRD *p_data, RID p_motion, bool p_pt, double p_step) {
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
	RD::CallbackResource resources[5];
	int count = 0;
	auto bind = [&](RID p_texture, RD::DataFormat p_format, bool p_write = false) -> uint64_t {
		if (!rd->texture_is_valid(p_texture)) {
			return 0;
		}
		RD::TextureFormat fmt = rd->texture_get_format(p_texture);
		Size2i expected = p_write ? target : size;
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
	args.slot = rd->get_recording_frame_slot();
	Vector2 jitter = cam->taa_jitter * Vector2(size) * 0.5f;
	args.jitter_x = jitter.x;
	args.jitter_y = jitter.y;
	args.near_z = cam->z_near;
	args.far_z = cam->z_far;
	args.delta_ms = float(MAX(p_step, 0.0) * 1000.0);
	// Reconfiguration recreates the per-view context. Also reset on camera cuts
	// and when returning from a fallback, without treating a readback as a new frame.
	args.reset = last_mode != int(args.mode) || last_pt != p_pt || last_frame + 1 != frame ||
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
