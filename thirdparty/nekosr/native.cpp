#include "native.h"
#include <new>
#ifdef VULKAN_ENABLED
#include "phaselab.h"
#endif
#ifdef D3D12_ENABLED
#include "d3d12/phaselab12.h"
#endif

namespace nekosr {
struct Context {
	Config cfg;
#ifdef VULKAN_ENABLED
	phaselab::Context *vk = nullptr;
#endif
#ifdef D3D12_ENABLED
	phaselab12::Context *dx = nullptr;
#endif
};

Context *create(const Config &cfg) noexcept {
	Context *ctx = new (std::nothrow) Context{cfg};
	if (!ctx) {
		return nullptr;
	}
#ifdef VULKAN_ENABLED
	if (!cfg.dx) {
		phaselab::CreateInfo info{};
		info.device = (VkDevice)cfg.device;
		info.physical = (VkPhysicalDevice)cfg.physical;
		info.maxInput = {cfg.w, cfg.h};
		info.output = {cfg.out_w, cfg.out_h};
		info.encoding = phaselab::Encoding::Hdr9e5;
		info.framesInFlight = cfg.slots;
		if (phaselab::create(info, &ctx->vk) == VK_SUCCESS) {
			return ctx;
		}
	}
#endif
#ifdef D3D12_ENABLED
	if (cfg.dx) {
		phaselab12::Config info{(ID3D12Device *)cfg.device, cfg.w, cfg.h, cfg.out_w, cfg.out_h, true, false, 6, cfg.slots};
		// Legacy D3D12 transitions are emitted by RD uniform sets. A native
		// callback only gets the render graph's enhanced barriers.
		D3D12_FEATURE_DATA_D3D12_OPTIONS12 options{};
		if (info.device && SUCCEEDED(info.device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS12, &options, sizeof(options))) &&
				options.EnhancedBarriersSupported && SUCCEEDED(phaselab12::create(info, &ctx->dx))) {
			return ctx;
		}
	}
#endif
	delete ctx;
	return nullptr;
}

void destroy(Context *ctx) noexcept {
	if (!ctx) {
		return;
	}
#ifdef VULKAN_ENABLED
	phaselab::destroy(ctx->vk);
#endif
#ifdef D3D12_ENABLED
	phaselab12::destroy(ctx->dx);
#endif
	delete ctx;
}

static bool dispatch(Context *ctx, const Frame &f, void *cmd, bool validate_only) noexcept {
	const Config &cfg = ctx->cfg;
#ifdef VULKAN_ENABLED
	if (ctx->vk) {
		phaselab::Dispatch d{};
		d.cmd = (VkCommandBuffer)cmd;
		d.slot = f.slot;
		d.render = {cfg.w, cfg.h};
		d.color.view = (VkImageView)f.color;
		d.depth.view = (VkImageView)f.depth;
		d.motion.view = (VkImageView)f.motion;
		d.output = (VkImageView)f.output;
		d.depthMode = phaselab::Depth::Reversed;
		d.nearPlane = f.near_z;
		d.farPlane = f.far_z;
		d.jitterX = f.jitter_x;
		d.jitterY = f.jitter_y;
		d.motionScaleX = float(cfg.w);
		d.motionScaleY = float(cfg.h);
		d.reset = f.reset;
		d.frameTimeMs = f.delta_ms;
		d.autoExposure = true;
		if (f.mode == LAYERS) {
			d.automatic = phaselab::Reactive::Layers;
			d.opaqueOnly.view = (VkImageView)f.opaque;
		} else if (f.mode == GUARD) {
			d.automatic = phaselab::Reactive::Guard;
		} else if (f.mode == FAST) {
			d.kernel = phaselab::Dispatch::Kernel::Fast;
		}
		return phaselab::dispatch(ctx->vk, d, validate_only) == VK_SUCCESS;
	}
#endif
#ifdef D3D12_ENABLED
	if (ctx->dx) {
		phaselab12::Frame d{};
		d.cmd = (ID3D12GraphicsCommandList *)cmd;
		d.slot = f.slot;
		d.width = cfg.w;
		d.height = cfg.h;
		d.color = {(ID3D12Resource *)f.color, DXGI_FORMAT_R16G16B16A16_FLOAT};
		d.depth.image = (ID3D12Resource *)f.depth;
		d.motion = {(ID3D12Resource *)f.motion, DXGI_FORMAT_R16G16_FLOAT};
		d.output = (ID3D12Resource *)f.output;
		switch (d.depth.image->GetDesc().Format) {
			case DXGI_FORMAT_R32G8X24_TYPELESS: d.depth.format = DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS; break;
			case DXGI_FORMAT_R24G8_TYPELESS: d.depth.format = DXGI_FORMAT_R24_UNORM_X8_TYPELESS; break;
			case DXGI_FORMAT_R32_TYPELESS: d.depth.format = DXGI_FORMAT_R32_FLOAT; break;
			default: break;
		}
		d.reversedZ = true;
		d.nearZ = f.near_z;
		d.farZ = f.far_z;
		d.jitterX = f.jitter_x;
		d.jitterY = f.jitter_y;
		d.scaleX = float(cfg.w);
		d.scaleY = float(cfg.h);
		d.reset = f.reset;
		d.frameTimeMs = f.delta_ms;
		d.autoExposure = true;
		if (f.mode == LAYERS) {
			d.automatic = phaselab12::Reactive::Layers;
			d.opaque = {(ID3D12Resource *)f.opaque, DXGI_FORMAT_R16G16B16A16_FLOAT};
		} else if (f.mode == GUARD) {
			d.automatic = phaselab12::Reactive::Guard;
		} else if (f.mode == FAST) {
			d.kernel = phaselab12::Frame::Kernel::Fast;
		}
		return SUCCEEDED(phaselab12::dispatch(ctx->dx, d, validate_only));
	}
#endif
	return false;
}

bool validate(Context *ctx, const Frame &f) noexcept {
	return dispatch(ctx, f, nullptr, true);
}

bool record(Context *ctx, const Frame &f, void *cmd) noexcept {
	return dispatch(ctx, f, cmd, false);
}
} // namespace nekosr
