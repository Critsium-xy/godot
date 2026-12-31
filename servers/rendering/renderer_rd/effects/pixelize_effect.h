/**************************************************************************/
/*  pixelize_effect.h                                                     */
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

#include "core/math/color.h"
#include "core/math/projection.h"
#include "core/math/rect2i.h"
#include "core/math/vector2i.h"
#include "servers/rendering/renderer_rd/pipeline_cache_rd.h"
#include "servers/rendering/renderer_rd/shaders/effects/pixelize_composite.glsl.gen.h"

namespace RendererRD {

class PixelizeEffect {
public:
	struct Settings {
		bool outer_outline_enabled = true;
		float outer_outline_darken = 0.55f;
		Color outer_outline_tint = Color(0.92f, 0.88f, 1.00f, 1.0f);
		float outer_outline_ink_mix = 0.15f;
		Color outer_outline_ink_color = Color(0.22f, 0.19f, 0.28f, 1.0f);
		float outer_outline_depth_bias = 0.10f;

		bool inner_outline_enabled = true;
		float inner_outline_depth_threshold = 0.16f;
		float inner_outline_darken = 0.62f;
		Color inner_outline_tint = Color(0.90f, 0.86f, 0.96f, 1.0f);
	};

private:
	enum Mode {
		MODE_SINGLE_SAMPLE,
		MODE_MSAA,
		MODE_DEPTH_ONLY_SINGLE_SAMPLE,
		MODE_DEPTH_ONLY_MSAA,
		MODE_DEPTH_NORMAL_ROUGHNESS_SINGLE_SAMPLE,
		MODE_DEPTH_NORMAL_ROUGHNESS_MSAA,
		MODE_MAX
	};

	enum {
		PIXELIZE_FLAG_OUTER_OUTLINE = (1u << 0),
		PIXELIZE_FLAG_INNER_OUTLINE = (1u << 1),
	};

	struct ParamsUBO {
		float projection[16];
		float inv_projection[16];
		float low_size[2];
		uint32_t flags;
		float outer_depth_bias;
		float outer_tint[3];
		float outer_darken;
		float outer_ink_color[3];
		float outer_ink_mix;
		float inner_tint[3];
		float inner_darken;
		float inner_depth_threshold;
		float sample_count;
		float pad[2];
	};
	static_assert(sizeof(ParamsUBO) == 208, "PixelizeEffect::ParamsUBO must be 208 bytes (std140 aligned)");

	PixelizeCompositeShaderRD shader;
	RID shader_version;
	PipelineCacheRD pipelines[MODE_MAX];
	RID params_ubo;

public:
	PixelizeEffect();
	~PixelizeEffect();

	void inject_depth(RID p_depth_framebuffer, RID p_low_depth, const Size2i &p_low_size, int p_sample_count = 1, bool p_write_normal_roughness = false, const Rect2i &p_render_region = Rect2i());
	void composite(RID p_dest_framebuffer, RID p_low_color, RID p_low_depth, const Size2i &p_low_size, const Projection &p_projection, const Settings &p_settings, int p_sample_count = 1, const Rect2i &p_render_region = Rect2i());
};

} // namespace RendererRD
