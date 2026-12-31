#pragma once

#include "core/math/vector2i.h"
#include "core/object/ref_counted.h"
#include "thirdparty/nekosr/native.h"

class RenderDataRD;

namespace RendererRD {
class CopyEffects;
class NekoSR : public RefCounted {
	nekosr::Context *context = nullptr;
	bool failed = false;
	bool prepared = false;
	nekosr::Mode mode = nekosr::PAIR;
	RID opaque;
	bool dx = false;
	uint64_t last_frame = 0;
	uint64_t last_generation = 0;
	int last_mode = -1;
	bool last_pt = false;
	bool last_transparent = false;
	bool last_orthogonal = false;
	bool last_external = false;
	int last_msaa = -1;
	Size2i capacity;
	Size2i output_size;
	uint64_t native_bytes = 0;
	String timing_prefix;

	static bool supported(const RenderDataRD *p_data);

public:
	bool is_prepared() const { return prepared && !failed; }
	RID get_opaque_texture() const { return opaque; }
	static void prepare(Ref<NekoSR> &r_view, const RenderDataRD *p_data, CopyEffects *p_copy, bool p_pt);
	void timestamp(bool p_start) const;
	bool matches_output(Size2i p_size) const { return output_size == p_size; }
	bool enqueue(const RenderDataRD *p_data, RID p_motion, RID p_exposure, float p_exposure_scale, bool p_pt, double p_step, RID p_composition = RID());
	~NekoSR();
};
} // namespace RendererRD
