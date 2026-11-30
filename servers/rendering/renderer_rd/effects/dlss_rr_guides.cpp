/**************************************************************************/
/*  dlss_rr_guides.cpp                                                    */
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

#include "dlss_rr_guides.h"

#include "servers/rendering/renderer_rd/storage_rd/material_storage.h"
#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"
#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

using namespace RendererRD;

DLSSRRGuidesEffect::DLSSRRGuidesEffect() {
	if (!HWRTScene::is_supported()) {
		return;
	}

	RD *rd = RD::get_singleton();
	Vector<String> modes;
	modes.push_back("");
	shader.initialize(modes);
	shader_version = shader.version_create();
	RID shader_rid = shader.version_get_shader(shader_version, 0);
	if (shader_rid.is_valid()) {
		pipeline = rd->compute_pipeline_create(shader_rid);
	}
	ubo = rd->uniform_buffer_create(sizeof(GuideUBO));
	initialized = pipeline.is_valid() && ubo.is_valid();
}

DLSSRRGuidesEffect::~DLSSRRGuidesEffect() {
	RD *rd = RD::get_singleton();
	if (!rd) {
		return;
	}
	if (pipeline.is_valid()) {
		rd->free_rid(pipeline);
	}
	if (shader_version.is_valid()) {
		shader.version_free(shader_version);
	}
	if (ubo.is_valid()) {
		rd->free_rid(ubo);
	}
}

void DLSSRRGuidesEffect::_ensure_buffers(Ref<RenderSceneBuffersRD> p_render_buffers) {
	const Size2i size = p_render_buffers->get_internal_size();
	if (p_render_buffers->has_texture(RB_SCOPE_HYBRID_DLSS_RR, RB_DLSS_RR_DIFFUSE_ALBEDO)) {
		RD::TextureFormat existing = RD::get_singleton()->texture_get_format(p_render_buffers->get_texture(RB_SCOPE_HYBRID_DLSS_RR, RB_DLSS_RR_DIFFUSE_ALBEDO));
		if ((int)existing.width == size.x && (int)existing.height == size.y) {
			return;
		}
		p_render_buffers->clear_context(RB_SCOPE_HYBRID_DLSS_RR);
	}

	RD::TextureFormat tf_rgba16;
	tf_rgba16.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
	tf_rgba16.width = size.width;
	tf_rgba16.height = size.height;
	tf_rgba16.texture_type = RD::TEXTURE_TYPE_2D;
	tf_rgba16.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT;

	p_render_buffers->create_texture_from_format(RB_SCOPE_HYBRID_DLSS_RR, RB_DLSS_RR_DIFFUSE_ALBEDO, tf_rgba16);
	p_render_buffers->create_texture_from_format(RB_SCOPE_HYBRID_DLSS_RR, RB_DLSS_RR_SPECULAR_ALBEDO, tf_rgba16);

	RD::TextureFormat tf_snorm8 = tf_rgba16;
	tf_snorm8.format = RD::DATA_FORMAT_R8G8B8A8_SNORM;
	p_render_buffers->create_texture_from_format(RB_SCOPE_HYBRID_DLSS_RR, RB_DLSS_RR_NORMAL_ROUGHNESS, tf_snorm8);

	RD::TextureFormat tf_r16 = tf_rgba16;
	tf_r16.format = RD::DATA_FORMAT_R16_SFLOAT;
	p_render_buffers->create_texture_from_format(RB_SCOPE_HYBRID_DLSS_RR, RB_DLSS_RR_SPECULAR_HIT_DIST, tf_r16);
}

void DLSSRRGuidesEffect::free_buffers(Ref<RenderSceneBuffersRD> p_render_buffers) {
	if (p_render_buffers.is_valid() && p_render_buffers->has_texture(RB_SCOPE_HYBRID_DLSS_RR, RB_DLSS_RR_DIFFUSE_ALBEDO)) {
		p_render_buffers->clear_context(RB_SCOPE_HYBRID_DLSS_RR);
	}
}

void DLSSRRGuidesEffect::generate(
		Ref<RenderSceneBuffersRD> p_render_buffers,
		const HWRTScene &p_hwrt_scene,
		RID p_color_texture,
		RID p_depth_texture,
		RID p_normal_roughness_texture,
		RID p_rt_refl_hit_dist_texture,
		const Projection &p_projection,
		const Transform3D &p_cam_transform,
		const Vector2 &p_taa_jitter,
		bool p_flip_y,
		DLSSRRGuideBuffers &r_guides) {
	r_guides = DLSSRRGuideBuffers();
	if (!initialized || !p_hwrt_scene.is_valid() || p_render_buffers.is_null() ||
			!p_color_texture.is_valid() || !p_depth_texture.is_valid() || !p_normal_roughness_texture.is_valid()) {
		return;
	}

	const Size2i screen_size = p_render_buffers->get_internal_size();
	if (screen_size.x <= 0 || screen_size.y <= 0) {
		return;
	}

	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	TextureStorage *texture_storage = TextureStorage::get_singleton();
	ERR_FAIL_NULL(uniform_set_cache);
	ERR_FAIL_NULL(material_storage);
	ERR_FAIL_NULL(texture_storage);

	_ensure_buffers(p_render_buffers);

	RID diffuse_tex = p_render_buffers->get_texture(RB_SCOPE_HYBRID_DLSS_RR, RB_DLSS_RR_DIFFUSE_ALBEDO);
	RID specular_tex = p_render_buffers->get_texture(RB_SCOPE_HYBRID_DLSS_RR, RB_DLSS_RR_SPECULAR_ALBEDO);
	RID normal_rough_tex = p_render_buffers->get_texture(RB_SCOPE_HYBRID_DLSS_RR, RB_DLSS_RR_NORMAL_ROUGHNESS);
	RID hit_dist_tex = p_render_buffers->get_texture(RB_SCOPE_HYBRID_DLSS_RR, RB_DLSS_RR_SPECULAR_HIT_DIST);

	RD *rd = RD::get_singleton();
	RID shader_rid = shader.version_get_shader(shader_version, 0);
	RID scene_uniform_set = p_hwrt_scene.get_scene_uniform_set(shader_rid, 0);
	RID texture_uniform_set = p_hwrt_scene.get_texture_uniform_set(shader_rid, 2);
	ERR_FAIL_COND(!scene_uniform_set.is_valid() || !texture_uniform_set.is_valid());

	Projection correction;
	correction.set_depth_correction(p_flip_y);
	correction.add_jitter_offset(p_taa_jitter);
	Projection inv_proj = (correction * p_projection).inverse();

	GuideUBO gubo = {};
	MaterialStorage::store_camera(inv_proj, gubo.inv_projection);
	MaterialStorage::store_transform(p_cam_transform, gubo.cam_transform);
	gubo.screen_size[0] = screen_size.x;
	gubo.screen_size[1] = screen_size.y;
	gubo.flags = 0;
	if (p_projection.is_orthogonal()) {
		gubo.flags |= (1u << 0);
	}
	bool has_rt_refl_hit_dist = false;
	if (p_rt_refl_hit_dist_texture.is_valid()) {
		has_rt_refl_hit_dist = true;
		gubo.flags |= (1u << 1);
	}
	rd->buffer_update(ubo, 0, sizeof(GuideUBO), &gubo);

	RID nearest_clamp = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID fallback_black = texture_storage->texture_rd_get_default(TextureStorage::DEFAULT_RD_TEXTURE_BLACK);

	RD::Uniform u_color(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ nearest_clamp, p_color_texture }));
	RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 1, Vector<RID>({ nearest_clamp, p_depth_texture }));
	RD::Uniform u_norm(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ nearest_clamp, p_normal_roughness_texture }));
	RD::Uniform u_hd_in(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 3, Vector<RID>({ nearest_clamp, has_rt_refl_hit_dist ? p_rt_refl_hit_dist_texture : fallback_black }));
	RD::Uniform u_out_diff(RD::UNIFORM_TYPE_IMAGE, 4, diffuse_tex);
	RD::Uniform u_out_spec(RD::UNIFORM_TYPE_IMAGE, 5, specular_tex);
	RD::Uniform u_out_nr(RD::UNIFORM_TYPE_IMAGE, 6, normal_rough_tex);
	RD::Uniform u_out_hd(RD::UNIFORM_TYPE_IMAGE, 7, hit_dist_tex);
	RD::Uniform u_params(RD::UNIFORM_TYPE_UNIFORM_BUFFER, 8, ubo);

	RID pass_uniform_set = uniform_set_cache->get_cache(shader_rid, 1, u_color, u_depth, u_norm, u_hd_in, u_out_diff, u_out_spec, u_out_nr, u_out_hd, u_params);

	rd->draw_command_begin_label("DLSS-RR Guide Buffers");
	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, pipeline);
	rd->compute_list_bind_uniform_set(cl, scene_uniform_set, 0);
	rd->compute_list_bind_uniform_set(cl, pass_uniform_set, 1);
	rd->compute_list_bind_uniform_set(cl, texture_uniform_set, 2);
	rd->compute_list_dispatch_threads(cl, screen_size.x, screen_size.y, 1);
	rd->compute_list_end();
	rd->draw_command_end_label();

	r_guides.active = true;
	r_guides.diffuse_albedo = diffuse_tex;
	r_guides.specular_albedo = specular_tex;
	r_guides.normal_roughness = normal_rough_tex;
	r_guides.specular_hit_dist = hit_dist_tex;
}
