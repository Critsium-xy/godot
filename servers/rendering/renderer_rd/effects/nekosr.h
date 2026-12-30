#pragma once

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

	static bool supported(const RenderDataRD *p_data);

public:
	bool is_prepared() const { return prepared && !failed; }
	void prepare(const RenderDataRD *p_data, CopyEffects *p_copy);
	bool enqueue(const RenderDataRD *p_data, RID p_motion, bool p_pt, double p_step);
	~NekoSR();
};
} // namespace RendererRD
