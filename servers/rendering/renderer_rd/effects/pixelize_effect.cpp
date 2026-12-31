/**************************************************************************/
/*  pixelize_effect.cpp                                                   */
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

#include "pixelize_effect.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

PixelizeEffect::PixelizeEffect() {
	Vector<String> modes;
	modes.push_back("\n"); // MODE_SINGLE_SAMPLE
	modes.push_back("\n#define USE_LOW_MSAA\n"); // MODE_MSAA
	modes.push_back("\n#define MODE_DEPTH_ONLY\n"); // MODE_DEPTH_ONLY_SINGLE_SAMPLE
	modes.push_back("\n#define MODE_DEPTH_ONLY\n#define USE_LOW_MSAA\n"); // MODE_DEPTH_ONLY_MSAA
	modes.push_back("\n#define MODE_DEPTH_ONLY\n#define WRITE_NORMAL_ROUGHNESS\n"); // MODE_DEPTH_NORMAL_ROUGHNESS_SINGLE_SAMPLE
	modes.push_back("\n#define MODE_DEPTH_ONLY\n#define WRITE_NORMAL_ROUGHNESS\n#define USE_LOW_MSAA\n"); // MODE_DEPTH_NORMAL_ROUGHNESS_MSAA
	shader.initialize(modes);
	shader_version = shader.version_create();

	RD::PipelineRasterizationState raster_state;
	raster_state.cull_mode = RD::POLYGON_CULL_DISABLED;

	RD::PipelineDepthStencilState depth_state;
	depth_state.enable_depth_test = true;
	depth_state.enable_depth_write = true;
	depth_state.depth_compare_operator = RD::COMPARE_OP_GREATER_OR_EQUAL;

	for (int i = 0; i < MODE_MAX; i++) {
		RID shader_rid = shader.version_get_shader(shader_version, i);
		const int color_attachments = (i == MODE_DEPTH_ONLY_SINGLE_SAMPLE || i == MODE_DEPTH_ONLY_MSAA) ? 0 : 1;
		pipelines[i].setup(
				shader_rid,
				RD::RENDER_PRIMITIVE_TRIANGLES,
				raster_state,
				RD::PipelineMultisampleState(),
				depth_state,
				RD::PipelineColorBlendState::create_disabled(color_attachments),
				0);
	}

	params_ubo = RD::get_singleton()->uniform_buffer_create(sizeof(ParamsUBO));
}

PixelizeEffect::~PixelizeEffect() {
	for (int i = 0; i < MODE_MAX; i++) {
		pipelines[i].clear();
	}
	if (params_ubo.is_valid()) {
		RD::get_singleton()->free_rid(params_ubo);
		params_ubo = RID();
	}
	if (shader_version.is_valid()) {
		shader.version_free(shader_version);
		shader_version = RID();
	}
}

void PixelizeEffect::inject_depth(RID p_depth_framebuffer, RID p_low_depth, const Size2i &p_low_size, int p_sample_count, bool p_write_normal_roughness, const Rect2i &p_render_region) {
	ERR_FAIL_COND(p_depth_framebuffer.is_null() || p_low_depth.is_null());
	ERR_FAIL_COND(p_low_size.x <= 0 || p_low_size.y <= 0);

	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	ParamsUBO ubo;
	memset(&ubo, 0, sizeof(ParamsUBO));

	ubo.low_size[0] = float(p_low_size.x);
	ubo.low_size[1] = float(p_low_size.y);
	ubo.sample_count = float(MAX(p_sample_count, 1));

	RD::get_singleton()->buffer_update(params_ubo, 0, sizeof(ParamsUBO), &ubo);

	RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	RD::Uniform u_low_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_sampler, p_low_depth }));
	RD::Uniform u_params(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 1, params_ubo);

	Mode mode;
	if (p_write_normal_roughness) {
		mode = p_sample_count > 1 ? MODE_DEPTH_NORMAL_ROUGHNESS_MSAA : MODE_DEPTH_NORMAL_ROUGHNESS_SINGLE_SAMPLE;
	} else {
		mode = p_sample_count > 1 ? MODE_DEPTH_ONLY_MSAA : MODE_DEPTH_ONLY_SINGLE_SAMPLE;
	}
	RID shader_rid = shader.version_get_shader(shader_version, mode);
	ERR_FAIL_COND(shader_rid.is_null());

	RD::get_singleton()->draw_command_begin_label("Pixelize Depth Inject");

	RD::DrawListID draw_list = RD::get_singleton()->draw_list_begin(p_depth_framebuffer, RD::DRAW_DEFAULT_ALL, Vector<Color>(), 1.0f, 0u, p_render_region);
	RD::get_singleton()->draw_list_bind_render_pipeline(draw_list, pipelines[mode].get_render_pipeline(RD::INVALID_ID, RD::get_singleton()->framebuffer_get_format(p_depth_framebuffer)));
	RD::get_singleton()->draw_list_bind_uniform_set(draw_list, uniform_set_cache->get_cache(shader_rid, 0, u_low_depth, u_params), 0);
	RD::get_singleton()->draw_list_draw(draw_list, false, 1u, 3u);
	RD::get_singleton()->draw_list_end();

	RD::get_singleton()->draw_command_end_label();
}

void PixelizeEffect::composite(RID p_dest_framebuffer, RID p_low_color, RID p_low_depth, const Size2i &p_low_size, const Projection &p_projection, const Settings &p_settings, int p_sample_count, const Rect2i &p_render_region) {
	ERR_FAIL_COND(p_dest_framebuffer.is_null() || p_low_color.is_null() || p_low_depth.is_null());
	ERR_FAIL_COND(p_low_size.x <= 0 || p_low_size.y <= 0);

	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL(material_storage);

	ParamsUBO ubo;
	memset(&ubo, 0, sizeof(ParamsUBO));

	MaterialStorage::store_camera(p_projection, ubo.projection);
	MaterialStorage::store_camera(p_projection.inverse(), ubo.inv_projection);

	ubo.low_size[0] = float(p_low_size.x);
	ubo.low_size[1] = float(p_low_size.y);
	ubo.flags = 0;
	if (p_settings.outer_outline_enabled) {
		ubo.flags |= PIXELIZE_FLAG_OUTER_OUTLINE;
	}
	if (p_settings.inner_outline_enabled) {
		ubo.flags |= PIXELIZE_FLAG_INNER_OUTLINE;
	}
	ubo.outer_depth_bias = MAX(0.0f, p_settings.outer_outline_depth_bias);

	Color outer_tint = p_settings.outer_outline_tint.srgb_to_linear();
	ubo.outer_tint[0] = outer_tint.r;
	ubo.outer_tint[1] = outer_tint.g;
	ubo.outer_tint[2] = outer_tint.b;
	ubo.outer_darken = CLAMP(p_settings.outer_outline_darken, 0.0f, 1.0f);

	Color outer_ink = p_settings.outer_outline_ink_color.srgb_to_linear();
	ubo.outer_ink_color[0] = outer_ink.r;
	ubo.outer_ink_color[1] = outer_ink.g;
	ubo.outer_ink_color[2] = outer_ink.b;
	ubo.outer_ink_mix = CLAMP(p_settings.outer_outline_ink_mix, 0.0f, 1.0f);

	Color inner_tint = p_settings.inner_outline_tint.srgb_to_linear();
	ubo.inner_tint[0] = inner_tint.r;
	ubo.inner_tint[1] = inner_tint.g;
	ubo.inner_tint[2] = inner_tint.b;
	ubo.inner_darken = CLAMP(p_settings.inner_outline_darken, 0.0f, 1.0f);
	ubo.inner_depth_threshold = MAX(0.001f, p_settings.inner_outline_depth_threshold);
	ubo.sample_count = float(MAX(p_sample_count, 1));

	RD::get_singleton()->buffer_update(params_ubo, 0, sizeof(ParamsUBO), &ubo);

	RID nearest_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	RD::Uniform u_low_color(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_sampler, p_low_color }));
	RD::Uniform u_low_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_sampler, p_low_depth }));
	RD::Uniform u_params(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 2, params_ubo);

	Mode mode = p_sample_count > 1 ? MODE_MSAA : MODE_SINGLE_SAMPLE;
	RID shader_rid = shader.version_get_shader(shader_version, mode);
	ERR_FAIL_COND(shader_rid.is_null());

	RD::get_singleton()->draw_command_begin_label("Pixelize Composite");

	RD::DrawListID draw_list = RD::get_singleton()->draw_list_begin(p_dest_framebuffer, RD::DRAW_DEFAULT_ALL, Vector<Color>(), 1.0f, 0u, p_render_region);
	RD::get_singleton()->draw_list_bind_render_pipeline(draw_list, pipelines[mode].get_render_pipeline(RD::INVALID_ID, RD::get_singleton()->framebuffer_get_format(p_dest_framebuffer)));
	RD::get_singleton()->draw_list_bind_uniform_set(draw_list, uniform_set_cache->get_cache(shader_rid, 0, u_low_color, u_low_depth, u_params), 0);
	RD::get_singleton()->draw_list_draw(draw_list, false, 1u, 3u);
	RD::get_singleton()->draw_list_end();

	RD::get_singleton()->draw_command_end_label();
}
