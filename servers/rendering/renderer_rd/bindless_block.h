/**************************************************************************/
/*  bindless_block.h                                                      */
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

#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "core/templates/local_vector.h"
#include "servers/rendering/rendering_device.h"

class BindlessBlock {
public:
	constexpr static uint32_t MAX_BINDLESS_TEXTURES = 128000;
	constexpr static uint32_t INITIAL_CAPACITY = 16384;
	constexpr static uint64_t SLOT_RETIRE_DELAY_FRAMES = 4;

	enum PipelineKind {
		PIPELINE_COMPUTE = 0,
		PIPELINE_RAYTRACING = 1,
		PIPELINE_KIND_MAX = 2,
	};

	void initialize(RenderingDevice *p_rd);

	// Idempotent per frame when passed a monotonically increasing frame_id (0 forces a pass).
	void begin_frame(uint64_t p_frame_id = 0);

	// Fast O(1) lookup for already-registered live textures (avoids RD format queries on hot paths).
	bool try_get_texture_index(RID p_texture, uint32_t &r_index) const;

	uint32_t add_texture(RID p_texture);

	// Returns a persistent, stage-compatible bindless uniform set (binding 0 = unbounded texture2D[]).
	// When UPDATE_AFTER_BIND is supported, flushes only dirty slot updates in-place without rebuilding the set.
	RID get_or_create_uniform_set(RID p_shader, uint32_t p_set_index, PipelineKind p_kind);

	// Convenience wrappers for Path Tracing (raytracing pipeline) and Compute callers (HWRT / Volumetric Fog).
	void finalize(RID p_shader, uint32_t p_set_index);
	RID get_uniform_set() const { return target_sets[PIPELINE_RAYTRACING].uniform_set; }
	RID get_compute_uniform_set(RID p_shader, uint32_t p_set_index) { return get_or_create_uniform_set(p_shader, p_set_index, PIPELINE_COMPUTE); }

	uint64_t get_texture_version() const { return texture_version; }
	uint32_t get_texture_count() const { return textures.size(); }
	bool is_initialized() const { return rd != nullptr; }
	bool is_finalized() const { return target_sets[PIPELINE_RAYTRACING].uniform_set.is_valid(); }
	bool is_using_update_after_bind() const { return use_update_after_bind; }

	void clear();
	~BindlessBlock();

private:
	struct PendingRetireSlot {
		uint32_t slot = 0;
		uint64_t retire_frame = 0;
	};

	struct TargetSet {
		RID uniform_set;
		uint32_t capacity = 0;
		uint64_t synced_version = 0;
		HashSet<uint32_t> dirty_slots;
	};

	void _mark_slot_dirty(uint32_t p_slot);
	void _retire_dead_slot(uint32_t p_slot, RID p_dead_texture);
	void _rebuild_target_set(TargetSet &r_target, RID p_shader, uint32_t p_set_index, uint32_t p_min_capacity);

	RenderingDevice *rd = nullptr;
	bool use_update_after_bind = false;
	uint32_t max_texture_capacity = MAX_BINDLESS_TEXTURES;
	LocalVector<RID> textures;
	HashMap<RID, uint32_t> texture_to_index;
	LocalVector<uint32_t> free_indices;
	uint32_t free_indices_count = 0; // logical top to avoid resize of free_indices array
	LocalVector<PendingRetireSlot> retire_queue;
	RID default_texture;
	TargetSet target_sets[PIPELINE_KIND_MAX];
	uint64_t texture_version = 1;
	uint64_t internal_frame_counter = 0;
	uint64_t last_begin_frame_id = 0;
	uint64_t cached_texture_free_epoch = 0;
};
