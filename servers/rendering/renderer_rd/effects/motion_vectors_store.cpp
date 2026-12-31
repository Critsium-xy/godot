/**************************************************************************/
/*  motion_vectors_store.cpp                                              */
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

#include "motion_vectors_store.h"

#include "servers/rendering/renderer_rd/uniform_set_cache_rd.h"

namespace RendererRD {

MotionVectorsStore::MotionVectorsStore() {
	Vector<String> modes;
	modes.push_back("");
	modes.push_back("#define DECODE_VELOCITY\n");
	modes.push_back("#define DECODE_VELOCITY\n#define WRITE_SPECULAR_MASK\n");

	motion_shader.initialize(modes);
	shader_version = motion_shader.version_create();

	pipeline = RD::get_singleton()->compute_pipeline_create(motion_shader.version_get_shader(shader_version, 0));
}

MotionVectorsStore::~MotionVectorsStore() {
	motion_shader.version_free(shader_version);
}

bool MotionVectorsStore::process(Ref<RenderSceneBuffersRD> p_render_buffers,
		const Projection &p_current_projection, const Transform3D &p_current_transform,
		const Projection &p_previous_projection, const Transform3D &p_previous_transform,
		RID p_decoded, RID p_specular_mask, RID p_color, RID p_normal_roughness,
		RID p_separate_specular, RID p_hit_dist, float p_z_near, float p_z_far, bool p_orthogonal) {
	MaterialStorage *material_storage = MaterialStorage::get_singleton();
	ERR_FAIL_NULL_V(material_storage, false);

	UniformSetCacheRD *uniform_set_cache = UniformSetCacheRD::get_singleton();
	ERR_FAIL_NULL_V(uniform_set_cache, false);

	uint32_t view_count = p_render_buffers->get_view_count();
	Size2i internal_size = p_render_buffers->get_internal_size();
	const bool write_specular = p_decoded.is_valid() && p_specular_mask.is_valid() && p_color.is_valid();
	const bool has_normal_roughness = write_specular && p_normal_roughness.is_valid();
	const bool has_separate_specular = write_specular && p_separate_specular.is_valid();
	const bool has_hit_dist = write_specular && p_hit_dist.is_valid();

	PushConstant push_constant;
	{
		push_constant.resolution[0] = internal_size.width;
		push_constant.resolution[1] = internal_size.height;
		push_constant.flags = (has_normal_roughness ? 1u : 0u) |
				(has_separate_specular ? 2u : 0u) |
				(has_hit_dist ? 4u : 0u) |
				(p_orthogonal ? 8u : 0u);
		push_constant.z_near = MAX(0.0001f, p_z_near);
		push_constant.z_far = MAX(push_constant.z_near + 0.01f, p_z_far);
		push_constant.pad[0] = 0.0f;
		push_constant.pad[1] = 0.0f;
		push_constant.pad[2] = 0.0f;

		Projection correction;
		correction.set_depth_correction(true, true, false);
		Projection reprojection = (correction * p_previous_projection) * p_previous_transform.affine_inverse() * p_current_transform * (correction * p_current_projection).inverse();
		RendererRD::MaterialStorage::store_camera(reprojection, push_constant.reprojection_matrix);
	}

	RID default_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_NEAREST, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);
	RID linear_sampler = material_storage->sampler_rd_get_default(RSE::CANVAS_ITEM_TEXTURE_FILTER_LINEAR, RSE::CANVAS_ITEM_TEXTURE_REPEAT_DISABLED);

	int mode_index = write_specular ? 2 : (p_decoded.is_valid() ? 1 : 0);
	RID shader = motion_shader.version_get_shader(shader_version, mode_index);
	ERR_FAIL_COND_V(shader.is_null(), false);

	RID active_pipeline = pipeline;
	if (write_specular) {
		if (decode_specular_pipeline.is_null()) {
			decode_specular_pipeline = RD::get_singleton()->compute_pipeline_create(shader);
		}
		active_pipeline = decode_specular_pipeline;
	} else if (p_decoded.is_valid()) {
		if (decode_pipeline.is_null()) {
			decode_pipeline = RD::get_singleton()->compute_pipeline_create(shader);
		}
		active_pipeline = decode_pipeline;
	}
	ERR_FAIL_COND_V(active_pipeline.is_null(), false);
	RD::get_singleton()->draw_command_begin_label("Motion Vector Store");
	RD::ComputeListID compute_list = RD::get_singleton()->compute_list_begin();
	RD::get_singleton()->compute_list_bind_compute_pipeline(compute_list, active_pipeline);

	for (uint32_t v = 0; v < view_count; v++) {
		RID velocity = p_render_buffers->get_velocity_buffer(false, v);
		RID depth = p_render_buffers->get_depth_texture(v);
		RD::Uniform u_depth(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 0, Vector<RID>({ default_sampler, depth }));
		RD::Uniform u_velocity(RD::UNIFORM_TYPE_IMAGE, 1, p_decoded.is_valid() ? p_decoded : velocity);

		RID uniform_set;
		if (write_specular) {
			RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ default_sampler, velocity }));
			RD::Uniform u_spec_mask(RD::UNIFORM_TYPE_IMAGE, 3, p_specular_mask);
			RD::Uniform u_color(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 4, Vector<RID>({ default_sampler, p_color }));
			RD::Uniform u_norm_rough(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 5, Vector<RID>({ default_sampler, has_normal_roughness ? p_normal_roughness : p_color }));
			RD::Uniform u_sep_spec(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 6, Vector<RID>({ default_sampler, has_separate_specular ? p_separate_specular : p_color }));
			RD::Uniform u_hit_dist(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 7, Vector<RID>({ linear_sampler, has_hit_dist ? p_hit_dist : p_color }));
			uniform_set = uniform_set_cache->get_cache(shader, 0, u_depth, u_velocity, u_source, u_spec_mask, u_color, u_norm_rough, u_sep_spec, u_hit_dist);
		} else if (p_decoded.is_valid()) {
			RD::Uniform u_source(RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE, 2, Vector<RID>({ default_sampler, velocity }));
			uniform_set = uniform_set_cache->get_cache(shader, 0, u_depth, u_velocity, u_source);
		} else {
			uniform_set = uniform_set_cache->get_cache(shader, 0, u_depth, u_velocity);
		}
		if (uniform_set.is_null()) {
			RD::get_singleton()->compute_list_end();
			RD::get_singleton()->draw_command_end_label();
			return false;
		}
		RD::get_singleton()->compute_list_bind_uniform_set(compute_list, uniform_set, 0);
		RD::get_singleton()->compute_list_set_push_constant(compute_list, &push_constant, sizeof(PushConstant));
		RD::get_singleton()->compute_list_dispatch_threads(compute_list, internal_size.width, internal_size.height, 1);
	}

	RD::get_singleton()->compute_list_end();

	RD::get_singleton()->draw_command_end_label();
	return true;
}

} //namespace RendererRD
