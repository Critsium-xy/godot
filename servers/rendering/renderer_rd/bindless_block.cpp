/**************************************************************************/
/*  bindless_block.cpp                                                    */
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

#include "bindless_block.h"

#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"

void BindlessBlock::initialize(RenderingDevice *p_rd) {
	ERR_FAIL_NULL(p_rd);

	if (rd != nullptr) {
		return;
	}

	rd = p_rd;
	use_update_after_bind = rd->has_feature(RenderingDevice::SUPPORTS_BINDLESS_UPDATE_AFTER_BIND);
	uint64_t set_limit = rd->limit_get(RenderingDevice::LIMIT_MAX_TEXTURES_PER_UNIFORM_SET);
	uint64_t stage_limit = rd->limit_get(RenderingDevice::LIMIT_MAX_TEXTURES_PER_SHADER_STAGE);
	// Reserve headroom for other sampled images bound in the same shader stage (matches Vulkan layout cap).
	uint64_t stage_headroom = (stage_limit > 64) ? (stage_limit - 64) : stage_limit;
	uint64_t hw_limit = MIN(set_limit, stage_headroom);
	max_texture_capacity = hw_limit > 0 ? (uint32_t)MIN((uint64_t)MAX_BINDLESS_TEXTURES, hw_limit) : MAX_BINDLESS_TEXTURES;
	max_texture_capacity = MAX(1u, max_texture_capacity);

	default_texture = RendererRD::TextureStorage::get_singleton()->texture_rd_get_default(
			RendererRD::TextureStorage::DEFAULT_RD_TEXTURE_WHITE);
	textures.push_back(default_texture);
	texture_to_index[default_texture] = 0;
}

void BindlessBlock::_mark_slot_dirty(uint32_t p_slot) {
	if (!use_update_after_bind) {
		return;
	}
	for (uint32_t k = 0; k < PIPELINE_KIND_MAX; k++) {
		if (target_sets[k].uniform_set.is_valid() && p_slot < target_sets[k].capacity) {
			target_sets[k].dirty_slots.insert(p_slot);
		}
	}
}

void BindlessBlock::_retire_dead_slot(uint32_t p_slot, RID p_dead_texture) {
	if (p_slot == 0 || p_slot >= textures.size()) {
		return;
	}
	if (p_dead_texture.is_valid() && p_dead_texture != default_texture) {
		texture_to_index.erase(p_dead_texture);
	}
	textures[p_slot] = default_texture;
	// Do NOT write default_texture into the live Vulkan descriptor set immediately:
	// in-flight command buffers from prior frames may still dynamically sample this slot
	// (the old VkImageView stays alive via RD's deferred disposal). Under Vulkan
	// UPDATE_UNUSED_WHILE_PENDING, defer overwriting the slot until the retirement window expires.
	for (uint32_t k = 0; k < PIPELINE_KIND_MAX; k++) {
		target_sets[k].dirty_slots.erase(p_slot);
	}
	retire_queue.push_back({ p_slot, internal_frame_counter + SLOT_RETIRE_DELAY_FRAMES });
	texture_version++;
}

void BindlessBlock::begin_frame(uint64_t p_frame_id) {
	if (!is_initialized()) {
		return;
	}

	if (p_frame_id != 0 && p_frame_id == last_begin_frame_id) {
		return;
	}
	last_begin_frame_id = p_frame_id;
	internal_frame_counter++;

	// Drain slots whose GPU retirement window has elapsed: now safe to overwrite with default_texture and reuse.
	if (!retire_queue.is_empty()) {
		uint32_t write_idx = 0;
		for (uint32_t i = 0; i < retire_queue.size(); i++) {
			if (internal_frame_counter >= retire_queue[i].retire_frame) {
				uint32_t slot = retire_queue[i].slot;
				_mark_slot_dirty(slot);
				if (free_indices_count < free_indices.size()) {
					free_indices[free_indices_count] = slot;
				} else {
					free_indices.push_back(slot);
				}
				++free_indices_count;
			} else {
				if (write_idx != i) {
					retire_queue[write_idx] = retire_queue[i];
				}
				write_idx++;
			}
		}
		retire_queue.resize(write_idx);
	}

	if (use_update_after_bind) {
		// In UPDATE_AFTER_BIND mode, uniform sets are NOT auto-invalidated when textures are freed.
		// Only scan slots when RenderingDevice has actually freed a texture since the last check.
		const uint64_t cur_free_epoch = rd->get_texture_free_epoch();
		if (cached_texture_free_epoch != cur_free_epoch) {
			cached_texture_free_epoch = cur_free_epoch;
			for (uint32_t i = 1; i < textures.size(); i++) {
				RID tex = textures[i];
				if (tex != default_texture && !rd->texture_is_valid(tex)) {
					_retire_dead_slot(i, tex);
				}
			}
		}

		// Clear any target set whose owning shader was externally freed.
		for (uint32_t k = 0; k < PIPELINE_KIND_MAX; k++) {
			if (target_sets[k].uniform_set.is_valid() && !rd->uniform_set_is_valid(target_sets[k].uniform_set)) {
				target_sets[k].uniform_set = RID();
				target_sets[k].capacity = 0;
				target_sets[k].dirty_slots.clear();
			}
		}
		return;
	}

	// Fallback path (no UPDATE_AFTER_BIND): check if any set was externally invalidated by texture destruction.
	bool any_invalidated = false;
	for (uint32_t k = 0; k < PIPELINE_KIND_MAX; k++) {
		if (target_sets[k].uniform_set.is_valid() && !rd->uniform_set_is_valid(target_sets[k].uniform_set)) {
			target_sets[k].uniform_set = RID();
			target_sets[k].capacity = 0;
			target_sets[k].dirty_slots.clear();
			any_invalidated = true;
		}
	}
	if (!any_invalidated) {
		return;
	}

	texture_to_index.clear();
	texture_to_index[default_texture] = 0;
	free_indices_count = 0;
	retire_queue.clear();

	for (uint32_t i = 1; i < textures.size(); i++) {
		if (textures[i] == default_texture || !rd->texture_is_valid(textures[i])) {
			textures[i] = default_texture;
			if (free_indices_count < free_indices.size()) {
				free_indices[free_indices_count] = i;
			} else {
				free_indices.push_back(i);
			}
			++free_indices_count;
		} else {
			texture_to_index[textures[i]] = i;
		}
	}

	texture_version++;
}

bool BindlessBlock::try_get_texture_index(RID p_texture, uint32_t &r_index) const {
	if (!is_initialized() || !p_texture.is_valid()) {
		return false;
	}
	HashMap<RID, uint32_t>::ConstIterator it = texture_to_index.find(p_texture);
	if (it != texture_to_index.end() && rd->texture_is_valid(p_texture)) {
		r_index = it->value;
		return true;
	}
	return false;
}

uint32_t BindlessBlock::add_texture(RID p_texture) {
	ERR_FAIL_COND_V_MSG(!is_initialized(), 0, "BindlessBlock not initialized. Call initialize() first.");

	if (!p_texture.is_valid()) {
		return 0;
	}

	HashMap<RID, uint32_t>::Iterator it = texture_to_index.find(p_texture);
	if (it != texture_to_index.end()) {
		if (rd->texture_is_valid(p_texture)) {
			return it->value;
		}
		// Texture died since begin_frame(): retire the slot and fall back to default_texture.
		_retire_dead_slot(it->value, p_texture);
		return 0;
	}

	// Cache miss: validate texture once on first registration.
	if (!rd->texture_is_valid(p_texture)) {
		return 0;
	}
	const RD::TextureFormat fmt = rd->texture_get_format(p_texture);
	if (fmt.texture_type != RD::TEXTURE_TYPE_2D || !(fmt.usage_bits & RD::TEXTURE_USAGE_SAMPLING_BIT)) {
		return 0;
	}

	if (textures.size() >= max_texture_capacity && free_indices_count == 0) {
		ERR_PRINT_ONCE("BindlessBlock: Maximum texture count exceeded. Using default texture.");
		return 0;
	}

	uint32_t index;
	if (free_indices_count > 0) {
		--free_indices_count;
		index = free_indices[free_indices_count];
		textures[index] = p_texture;
	} else {
		index = textures.size();
		textures.push_back(p_texture);
	}

	texture_to_index[p_texture] = index;
	_mark_slot_dirty(index);
	texture_version++;
	return index;
}

void BindlessBlock::_rebuild_target_set(TargetSet &r_target, RID p_shader, uint32_t p_set_index, uint32_t p_min_capacity) {
	if (r_target.uniform_set.is_valid() && rd->uniform_set_is_valid(r_target.uniform_set)) {
		rd->free_rid(r_target.uniform_set);
	}
	r_target.uniform_set = RID();
	r_target.capacity = 0;
	r_target.dirty_slots.clear();

	uint32_t alloc_capacity = textures.size();
	if (use_update_after_bind) {
		uint32_t initial_cap = MIN(INITIAL_CAPACITY, max_texture_capacity);
		uint32_t target_cap = MAX(initial_cap, p_min_capacity);
		uint32_t cap = initial_cap;
		while (cap < target_cap && cap < max_texture_capacity) {
			cap = MIN(cap * 2u, max_texture_capacity);
		}
		alloc_capacity = MIN(cap, max_texture_capacity);
	}

	Vector<RD::Uniform> uniforms;
	RD::Uniform u;
	u.uniform_type = RD::UNIFORM_TYPE_TEXTURE;
	u.binding = 0;
	u.variable_count = true;
	u.variable_count_capacity = alloc_capacity;
	u.update_after_bind = use_update_after_bind;
	for (uint32_t i = 0; i < textures.size(); i++) {
		RID tex = textures[i];
		if (!tex.is_valid() || !rd->texture_is_valid(tex)) {
			if (i > 0 && tex != default_texture) {
				_retire_dead_slot(i, tex);
			}
			tex = default_texture;
		}
		u.append_id(tex);
	}
	uniforms.push_back(u);

	r_target.uniform_set = rd->uniform_set_create(uniforms, p_shader, p_set_index);
	ERR_FAIL_COND_MSG(!r_target.uniform_set.is_valid(), "Failed to create bindless uniform set.");
	rd->set_resource_name(r_target.uniform_set, use_update_after_bind ? "Bindless Texture Set (UAB)" : "Bindless Texture Set");
	r_target.capacity = alloc_capacity;
	r_target.synced_version = texture_version;
}

RID BindlessBlock::get_or_create_uniform_set(RID p_shader, uint32_t p_set_index, PipelineKind p_kind) {
	ERR_FAIL_COND_V_MSG(!is_initialized(), RID(), "BindlessBlock not initialized.");
	ERR_FAIL_COND_V_MSG(textures.is_empty(), RID(), "BindlessBlock has no textures.");
	ERR_FAIL_COND_V(!p_shader.is_valid(), RID());
	ERR_FAIL_INDEX_V(p_kind, PIPELINE_KIND_MAX, RID());

	TargetSet &target = target_sets[p_kind];
	const bool valid = target.uniform_set.is_valid() && rd->uniform_set_is_valid(target.uniform_set);

	if (use_update_after_bind) {
		if (!valid || textures.size() > target.capacity) {
			_rebuild_target_set(target, p_shader, p_set_index, textures.size());
			return target.uniform_set;
		}
		if (!target.dirty_slots.is_empty()) {
			LocalVector<RenderingDevice::BindlessTextureSlotUpdate> updates;
			updates.reserve(target.dirty_slots.size());
			LocalVector<uint32_t> dead_slots;
			for (uint32_t slot : target.dirty_slots) {
				if (slot >= textures.size() || slot >= target.capacity) {
					continue;
				}
				RID tex = textures[slot];
				if (!tex.is_valid() || !rd->texture_is_valid(tex)) {
					if (slot > 0 && tex != default_texture) {
						dead_slots.push_back(slot);
					}
					continue;
				}
				updates.push_back({ slot, tex });
			}
			target.dirty_slots.clear();
			for (uint32_t dead_slot : dead_slots) {
				_retire_dead_slot(dead_slot, textures[dead_slot]);
			}
			if (!updates.is_empty()) {
				rd->uniform_set_update_texture_slots(target.uniform_set, 0, updates);
			}
		}
		target.synced_version = texture_version;
		return target.uniform_set;
	}

	// Fallback path (no UPDATE_AFTER_BIND): rebuild whenever texture_version advances.
	if (!valid || target.synced_version != texture_version) {
		_rebuild_target_set(target, p_shader, p_set_index, textures.size());
	}
	return target.uniform_set;
}

void BindlessBlock::finalize(RID p_shader, uint32_t p_set_index) {
	get_or_create_uniform_set(p_shader, p_set_index, PIPELINE_RAYTRACING);
}

void BindlessBlock::clear() {
	for (uint32_t k = 0; k < PIPELINE_KIND_MAX; k++) {
		if (target_sets[k].uniform_set.is_valid() && rd && rd->uniform_set_is_valid(target_sets[k].uniform_set)) {
			rd->free_rid(target_sets[k].uniform_set);
		}
		target_sets[k].uniform_set = RID();
		target_sets[k].capacity = 0;
		target_sets[k].synced_version = 0;
		target_sets[k].dirty_slots.clear();
	}
	textures.clear();
	texture_to_index.clear();
	free_indices.clear();
	free_indices_count = 0;
	retire_queue.clear();
	rd = nullptr;
	use_update_after_bind = false;
	internal_frame_counter = 0;
	last_begin_frame_id = 0;
}

BindlessBlock::~BindlessBlock() {
	clear();
}
