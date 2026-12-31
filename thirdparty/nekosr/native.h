#pragma once
#include <stdint.h>

// Narrow interface: no engine, Windows or graphics headers in the public types.
namespace nekosr {
// Keep 0..3 loadable for previously serialized projects.
enum Mode { PAIR, LAYERS, GUARD, FAST, ECHO, PULSE, QUALITY };
struct Config {
	uint64_t device, physical;
	uint32_t w, h, out_w, out_h, slots;
	bool dx;
};
struct Frame {
	uint64_t color, depth, motion, opaque, output, exposure, composition;
	uint32_t width, height;
	uint32_t slot;
	Mode mode;
	float jitter_x, jitter_y, near_z, far_z, delta_ms;
	float sharpness, exposure_scale, stability;
	bool reset, orthogonal, transparent, reactive;
};
struct Context;
Context *create(const Config &cfg) noexcept;
bool validate(Context *ctx, const Frame &frame) noexcept;
bool record(Context *ctx, const Frame &frame, void *cmd) noexcept;
uint64_t allocated_bytes(const Context *ctx) noexcept;
bool built_pipelines(const Context *ctx) noexcept;
void destroy(Context *ctx) noexcept;
} // namespace nekosr
