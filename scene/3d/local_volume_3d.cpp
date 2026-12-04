/**************************************************************************/
/*  local_volume_3d.cpp                                                   */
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

#include "local_volume_3d.h"

#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "core/os/os.h"
#include "scene/resources/3d/world_3d.h"
#include "servers/rendering/rendering_server.h"

namespace {

struct LocalVolumePresetData {
	float density;
	float coverage;
	float detail_erosion;
	Color albedo_color;
	float absorption;
	float anisotropy;
	Color emission_color;
	float emission_energy;
	float emission_threshold;
	float shadow_strength;
	float shadow_softness;
};

static const LocalVolumePresetData LOCAL_VOLUME_PRESETS[] = {
	// PRESET_CLOUD (1)
	{ 0.06f, 0.70f, 0.35f, Color(1.0f, 1.0f, 1.0f, 1.0f), 1.0f, 0.60f, Color(1.0f, 0.42f, 0.08f, 1.0f), 0.0f, 0.45f, 0.85f, 0.45f },
	// PRESET_SMOKE (2)
	{ 0.14f, 0.76f, 0.50f, Color(0.18f, 0.19f, 0.21f, 1.0f), 2.2f, 0.25f, Color(1.0f, 0.42f, 0.08f, 1.0f), 0.0f, 0.45f, 0.95f, 0.30f },
	// PRESET_FIRE_SMOKE (3)
	{ 0.16f, 0.75f, 0.48f, Color(0.16f, 0.15f, 0.15f, 1.0f), 2.0f, 0.30f, Color(1.0f, 0.38f, 0.06f, 1.0f), 8.0f, 0.55f, 0.92f, 0.35f },
	// PRESET_TOXIC_MIST (4)
	{ 0.05f, 0.78f, 0.30f, Color(0.32f, 0.85f, 0.38f, 1.0f), 0.85f, 0.45f, Color(0.25f, 1.0f, 0.35f, 1.0f), 1.2f, 0.20f, 0.45f, 0.70f },
	// PRESET_STEAM (5)
	{ 0.04f, 0.65f, 0.25f, Color(0.95f, 0.96f, 0.98f, 1.0f), 0.65f, 0.72f, Color(1.0f, 0.42f, 0.08f, 1.0f), 0.0f, 0.45f, 0.35f, 0.80f },
};

static bool _preset_matches(const RenderingServerTypes::LocalVolumeParams &p, const LocalVolumePresetData &d) {
	return Math::is_equal_approx(p.density, d.density) &&
			Math::is_equal_approx(p.coverage, d.coverage) &&
			Math::is_equal_approx(p.detail_erosion, d.detail_erosion) &&
			p.albedo_color.is_equal_approx(d.albedo_color) &&
			Math::is_equal_approx(p.absorption, d.absorption) &&
			Math::is_equal_approx(p.anisotropy, d.anisotropy) &&
			(d.emission_energy <= 0.0f ? p.emission_energy <= 0.0f : (Math::is_equal_approx(p.emission_energy, d.emission_energy) && p.emission_color.is_equal_approx(d.emission_color))) &&
			Math::is_equal_approx(p.emission_threshold, d.emission_threshold) &&
			Math::is_equal_approx(p.shadow_strength, d.shadow_strength) &&
			Math::is_equal_approx(p.shadow_softness, d.shadow_softness);
}

static void _apply_preset_fields(RenderingServerTypes::LocalVolumeParams &r_dst, const LocalVolumePresetData &p_src) {
	r_dst.density = p_src.density;
	r_dst.coverage = p_src.coverage;
	r_dst.detail_erosion = p_src.detail_erosion;
	r_dst.albedo_color = p_src.albedo_color;
	r_dst.absorption = p_src.absorption;
	r_dst.anisotropy = p_src.anisotropy;
	r_dst.emission_color = p_src.emission_color;
	r_dst.emission_energy = p_src.emission_energy;
	r_dst.emission_threshold = p_src.emission_threshold;
	r_dst.shadow_strength = p_src.shadow_strength;
	r_dst.shadow_softness = p_src.shadow_softness;
}

static void _copy_preset_fields(RenderingServerTypes::LocalVolumeParams &r_dst, const RenderingServerTypes::LocalVolumeParams &p_src) {
	r_dst.density = p_src.density;
	r_dst.coverage = p_src.coverage;
	r_dst.detail_erosion = p_src.detail_erosion;
	r_dst.albedo_color = p_src.albedo_color;
	r_dst.absorption = p_src.absorption;
	r_dst.anisotropy = p_src.anisotropy;
	r_dst.emission_color = p_src.emission_color;
	r_dst.emission_energy = p_src.emission_energy;
	r_dst.emission_threshold = p_src.emission_threshold;
	r_dst.shadow_strength = p_src.shadow_strength;
	r_dst.shadow_softness = p_src.shadow_softness;
}

} // namespace

void LocalVolume3D::_sync_params() {
	if (!volume_rid.is_valid()) {
		return;
	}
	RS::get_singleton()->local_volume_set_parameters(volume_rid, params);
}

void LocalVolume3D::_sync_transform() {
	if (!volume_rid.is_valid() || !is_inside_tree()) {
		return;
	}
	RS::get_singleton()->local_volume_set_transform(volume_rid, get_global_transform());
}

void LocalVolume3D::_sync_visibility() {
	if (!volume_rid.is_valid()) {
		return;
	}
	bool vis = is_inside_tree() && is_visible_in_tree();
	RS::get_singleton()->local_volume_set_visible(volume_rid, vis);
}

void LocalVolume3D::_sync_scenario(bool p_entered) {
	if (!volume_rid.is_valid()) {
		return;
	}
	RID scenario_rid;
	if (p_entered && is_inside_tree()) {
		Ref<World3D> w3d = get_world_3d();
		if (w3d.is_valid()) {
			scenario_rid = w3d->get_scenario();
		}
	}
	RS::get_singleton()->local_volume_set_scenario(volume_rid, scenario_rid);
}

void LocalVolume3D::_on_material_changed() {
	RID new_rid = material.is_valid() ? material->get_rid() : RID();
	if (params.material != new_rid) {
		params.material = new_rid;
		_sync_params();
	}
	update_configuration_warnings();
}

void LocalVolume3D::_notification(int p_what) {
	switch (p_what) {
		case NOTIFICATION_ENTER_WORLD: {
			_sync_scenario(true);
			_sync_transform();
			_sync_visibility();
		} break;
		case NOTIFICATION_EXIT_WORLD: {
			_sync_scenario(false);
			if (volume_rid.is_valid()) {
				RS::get_singleton()->local_volume_set_visible(volume_rid, false);
			}
		} break;
		case NOTIFICATION_TRANSFORM_CHANGED: {
			_sync_transform();
		} break;
		case NOTIFICATION_VISIBILITY_CHANGED: {
			_sync_visibility();
		} break;
	}
}

void LocalVolume3D::set_preset(Preset p_preset) {
	if (p_preset == PRESET_CUSTOM) {
		if (has_saved_custom) {
			_copy_preset_fields(params, saved_custom_params);
			_sync_params();
			notify_property_list_changed();
		}
		return;
	}
	int idx = int(p_preset) - 1;
	if (idx < 0 || idx >= int(std::size(LOCAL_VOLUME_PRESETS))) {
		return;
	}
	if (get_preset() == PRESET_CUSTOM) {
		saved_custom_params = params;
		has_saved_custom = true;
	}
	_apply_preset_fields(params, LOCAL_VOLUME_PRESETS[idx]);
	_sync_params();
	notify_property_list_changed();
}

LocalVolume3D::Preset LocalVolume3D::get_preset() const {
	for (int i = 0; i < int(std::size(LOCAL_VOLUME_PRESETS)); i++) {
		if (_preset_matches(params, LOCAL_VOLUME_PRESETS[i])) {
			return Preset(i + 1);
		}
	}
	return PRESET_CUSTOM;
}

void LocalVolume3D::set_material(const Ref<Material> &p_material) {
	if (material == p_material) {
		return;
	}
	if (material.is_valid()) {
		material->disconnect_changed(callable_mp(this, &LocalVolume3D::_on_material_changed));
	}
	bool had = material.is_valid();
	material = p_material;
	if (material.is_valid()) {
		material->connect_changed(callable_mp(this, &LocalVolume3D::_on_material_changed));
	}
	params.material = material.is_valid() ? material->get_rid() : RID();
	_sync_params();
	if (had != material.is_valid()) {
		notify_property_list_changed();
	}
	update_configuration_warnings();
}

Ref<Material> LocalVolume3D::get_material() const {
	return material;
}

#define LV_PROP(m_type, m_setter, m_getter, m_field, m_expr) \
	void LocalVolume3D::m_setter(m_type p_val) { \
		m_type v = (m_expr); \
		if (params.m_field == v) { \
			return; \
		} \
		params.m_field = v; \
		_sync_params(); \
	} \
	m_type LocalVolume3D::m_getter() const { return params.m_field; }

#define LV_PROP_REF(m_type, m_setter, m_getter, m_field) \
	void LocalVolume3D::m_setter(const m_type &p_val) { \
		if (params.m_field == p_val) { \
			return; \
		} \
		params.m_field = p_val; \
		_sync_params(); \
	} \
	m_type LocalVolume3D::m_getter() const { return params.m_field; }

LV_PROP(int, set_bake_resolution, get_bake_resolution, bake_resolution, CLAMP(p_val, 16, 128))

void LocalVolume3D::set_shape(Shape p_shape) {
	int s = int(p_shape);
	if (params.shape == s) {
		return;
	}
	params.shape = s;
	_sync_params();
	update_gizmos();
}
LocalVolume3D::Shape LocalVolume3D::get_shape() const { return Shape(params.shape); }

void LocalVolume3D::set_blend_mode(BlendMode p_mode) {
	int m = int(p_mode);
	if (params.blend_mode == m) {
		return;
	}
	params.blend_mode = m;
	_sync_params();
	notify_property_list_changed();
}
LocalVolume3D::BlendMode LocalVolume3D::get_blend_mode() const { return BlendMode(params.blend_mode); }

void LocalVolume3D::set_size(const Vector3 &p_size) {
	Vector3 s(MAX(p_size.x, 0.01f), MAX(p_size.y, 0.01f), MAX(p_size.z, 0.01f));
	if (params.size == s) {
		return;
	}
	params.size = s;
	_sync_params();
	update_gizmos();
}
Vector3 LocalVolume3D::get_size() const { return params.size; }

LV_PROP(float, set_edge_fade, get_edge_fade, edge_fade, CLAMP(p_val, 0.01f, 1.0f))
LV_PROP(float, set_density, get_density, density, MAX(p_val, 0.0f))
LV_PROP(float, set_coverage, get_coverage, coverage, CLAMP(p_val, 0.0f, 1.0f))
LV_PROP(float, set_noise_scale, get_noise_scale, noise_scale, MAX(p_val, 0.05f))
LV_PROP(float, set_detail_erosion, get_detail_erosion, detail_erosion, CLAMP(p_val, 0.0f, 1.0f))
LV_PROP_REF(Color, set_albedo_color, get_albedo_color, albedo_color)
LV_PROP(float, set_absorption, get_absorption, absorption, CLAMP(p_val, 0.05f, 10.0f))
LV_PROP(float, set_anisotropy, get_anisotropy, anisotropy, CLAMP(p_val, -0.8f, 0.95f))
LV_PROP_REF(Color, set_emission_color, get_emission_color, emission_color)
LV_PROP(float, set_emission_energy, get_emission_energy, emission_energy, MAX(p_val, 0.0f))
LV_PROP(float, set_emission_threshold, get_emission_threshold, emission_threshold, CLAMP(p_val, 0.0f, 0.95f))
LV_PROP_REF(Vector2, set_wind_direction, get_wind_direction, wind_direction)
LV_PROP(float, set_wind_speed, get_wind_speed, wind_speed, MAX(p_val, 0.0f))
LV_PROP(bool, set_cast_shadow, get_cast_shadow, cast_shadow, p_val)
LV_PROP(bool, set_receive_shadow, get_receive_shadow, receive_shadow, p_val)
LV_PROP(bool, set_receive_gi, get_receive_gi, receive_gi, p_val)
LV_PROP(float, set_shadow_strength, get_shadow_strength, shadow_strength, CLAMP(p_val, 0.0f, 1.0f))
LV_PROP(float, set_shadow_softness, get_shadow_softness, shadow_softness, CLAMP(p_val, 0.0f, 1.0f))

#undef LV_PROP
#undef LV_PROP_REF

void LocalVolume3D::_validate_property(PropertyInfo &p_property) const {
	if (material.is_null() && p_property.name == "bake_resolution") {
		p_property.usage = PROPERTY_USAGE_NO_EDITOR;
	}
	if (material.is_valid() && (p_property.name == "coverage" || p_property.name == "edge_fade")) {
		p_property.usage = PROPERTY_USAGE_NO_EDITOR;
	}
	if (params.blend_mode == BLEND_SUBTRACT) {
		if (p_property.name == "albedo_color" || p_property.name == "absorption" || p_property.name == "anisotropy" ||
				p_property.name == "receive_shadow" || p_property.name == "receive_gi" || p_property.name == "shadow_strength" || p_property.name == "shadow_softness" ||
				p_property.name.begins_with("emission_")) {
			p_property.usage = PROPERTY_USAGE_NO_EDITOR;
		}
	}
}

PackedStringArray LocalVolume3D::get_configuration_warnings() const {
	PackedStringArray warnings = Node3D::get_configuration_warnings();
	if (OS::get_singleton()->get_current_rendering_method() != "forward_plus") {
		warnings.push_back(RTR("LocalVolume3D is only supported when using the Forward+ renderer."));
	}
	if (material.is_valid() && material->get_shader_mode() != Shader::MODE_FOG) {
		warnings.push_back(RTR("LocalVolume3D only supports FogMaterial or ShaderMaterial with 'shader_type fog'."));
	}
	return warnings;
}

void LocalVolume3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_preset", "preset"), &LocalVolume3D::set_preset);
	ClassDB::bind_method(D_METHOD("get_preset"), &LocalVolume3D::get_preset);
	ClassDB::bind_method(D_METHOD("set_material", "material"), &LocalVolume3D::set_material);
	ClassDB::bind_method(D_METHOD("get_material"), &LocalVolume3D::get_material);
	ClassDB::bind_method(D_METHOD("set_bake_resolution", "resolution"), &LocalVolume3D::set_bake_resolution);
	ClassDB::bind_method(D_METHOD("get_bake_resolution"), &LocalVolume3D::get_bake_resolution);
	ClassDB::bind_method(D_METHOD("set_shape", "shape"), &LocalVolume3D::set_shape);
	ClassDB::bind_method(D_METHOD("get_shape"), &LocalVolume3D::get_shape);
	ClassDB::bind_method(D_METHOD("set_blend_mode", "blend_mode"), &LocalVolume3D::set_blend_mode);
	ClassDB::bind_method(D_METHOD("get_blend_mode"), &LocalVolume3D::get_blend_mode);
	ClassDB::bind_method(D_METHOD("set_size", "size"), &LocalVolume3D::set_size);
	ClassDB::bind_method(D_METHOD("get_size"), &LocalVolume3D::get_size);
	ClassDB::bind_method(D_METHOD("set_edge_fade", "edge_fade"), &LocalVolume3D::set_edge_fade);
	ClassDB::bind_method(D_METHOD("get_edge_fade"), &LocalVolume3D::get_edge_fade);
	ClassDB::bind_method(D_METHOD("set_density", "density"), &LocalVolume3D::set_density);
	ClassDB::bind_method(D_METHOD("get_density"), &LocalVolume3D::get_density);
	ClassDB::bind_method(D_METHOD("set_coverage", "coverage"), &LocalVolume3D::set_coverage);
	ClassDB::bind_method(D_METHOD("get_coverage"), &LocalVolume3D::get_coverage);
	ClassDB::bind_method(D_METHOD("set_noise_scale", "noise_scale"), &LocalVolume3D::set_noise_scale);
	ClassDB::bind_method(D_METHOD("get_noise_scale"), &LocalVolume3D::get_noise_scale);
	ClassDB::bind_method(D_METHOD("set_detail_erosion", "detail_erosion"), &LocalVolume3D::set_detail_erosion);
	ClassDB::bind_method(D_METHOD("get_detail_erosion"), &LocalVolume3D::get_detail_erosion);
	ClassDB::bind_method(D_METHOD("set_albedo_color", "albedo_color"), &LocalVolume3D::set_albedo_color);
	ClassDB::bind_method(D_METHOD("get_albedo_color"), &LocalVolume3D::get_albedo_color);
	ClassDB::bind_method(D_METHOD("set_absorption", "absorption"), &LocalVolume3D::set_absorption);
	ClassDB::bind_method(D_METHOD("get_absorption"), &LocalVolume3D::get_absorption);
	ClassDB::bind_method(D_METHOD("set_anisotropy", "anisotropy"), &LocalVolume3D::set_anisotropy);
	ClassDB::bind_method(D_METHOD("get_anisotropy"), &LocalVolume3D::get_anisotropy);
	ClassDB::bind_method(D_METHOD("set_emission_color", "emission_color"), &LocalVolume3D::set_emission_color);
	ClassDB::bind_method(D_METHOD("get_emission_color"), &LocalVolume3D::get_emission_color);
	ClassDB::bind_method(D_METHOD("set_emission_energy", "emission_energy"), &LocalVolume3D::set_emission_energy);
	ClassDB::bind_method(D_METHOD("get_emission_energy"), &LocalVolume3D::get_emission_energy);
	ClassDB::bind_method(D_METHOD("set_emission_threshold", "emission_threshold"), &LocalVolume3D::set_emission_threshold);
	ClassDB::bind_method(D_METHOD("get_emission_threshold"), &LocalVolume3D::get_emission_threshold);
	ClassDB::bind_method(D_METHOD("set_wind_direction", "wind_direction"), &LocalVolume3D::set_wind_direction);
	ClassDB::bind_method(D_METHOD("get_wind_direction"), &LocalVolume3D::get_wind_direction);
	ClassDB::bind_method(D_METHOD("set_wind_speed", "wind_speed"), &LocalVolume3D::set_wind_speed);
	ClassDB::bind_method(D_METHOD("get_wind_speed"), &LocalVolume3D::get_wind_speed);
	ClassDB::bind_method(D_METHOD("set_cast_shadow", "cast_shadow"), &LocalVolume3D::set_cast_shadow);
	ClassDB::bind_method(D_METHOD("get_cast_shadow"), &LocalVolume3D::get_cast_shadow);
	ClassDB::bind_method(D_METHOD("set_receive_shadow", "receive_shadow"), &LocalVolume3D::set_receive_shadow);
	ClassDB::bind_method(D_METHOD("get_receive_shadow"), &LocalVolume3D::get_receive_shadow);
	ClassDB::bind_method(D_METHOD("set_receive_gi", "receive_gi"), &LocalVolume3D::set_receive_gi);
	ClassDB::bind_method(D_METHOD("get_receive_gi"), &LocalVolume3D::get_receive_gi);
	ClassDB::bind_method(D_METHOD("set_shadow_strength", "shadow_strength"), &LocalVolume3D::set_shadow_strength);
	ClassDB::bind_method(D_METHOD("get_shadow_strength"), &LocalVolume3D::get_shadow_strength);
	ClassDB::bind_method(D_METHOD("set_shadow_softness", "shadow_softness"), &LocalVolume3D::set_shadow_softness);
	ClassDB::bind_method(D_METHOD("get_shadow_softness"), &LocalVolume3D::get_shadow_softness);

	ADD_PROPERTY(PropertyInfo(Variant::INT, "preset", PROPERTY_HINT_ENUM, "Custom,Cloud,Smoke,Fire & Smoke,Toxic / Magic Mist,Steam", PROPERTY_USAGE_EDITOR), "set_preset", "get_preset");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "material", PROPERTY_HINT_RESOURCE_TYPE, "FogMaterial,ShaderMaterial"), "set_material", "get_material");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "bake_resolution", PROPERTY_HINT_ENUM, "16:16,32:32,48:48,64:64,96:96,128:128"), "set_bake_resolution", "get_bake_resolution");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shape", PROPERTY_HINT_ENUM, "Box,Ellipsoid,Cylinder"), "set_shape", "get_shape");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "blend_mode", PROPERTY_HINT_ENUM, "Add,Subtract"), "set_blend_mode", "get_blend_mode");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "size", PROPERTY_HINT_RANGE, "0.01,1024,0.01,or_greater,suffix:m"), "set_size", "get_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "edge_fade", PROPERTY_HINT_RANGE, "0.01,1.0,0.01"), "set_edge_fade", "get_edge_fade");

	ADD_GROUP("Appearance", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "density", PROPERTY_HINT_RANGE, "0.0,0.5,0.002,or_greater"), "set_density", "get_density");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "coverage", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_coverage", "get_coverage");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "noise_scale", PROPERTY_HINT_RANGE, "0.05,10.0,0.05,or_greater"), "set_noise_scale", "get_noise_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_erosion", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_detail_erosion", "get_detail_erosion");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "albedo_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_albedo_color", "get_albedo_color");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "absorption", PROPERTY_HINT_RANGE, "0.05,10.0,0.05"), "set_absorption", "get_absorption");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "anisotropy", PROPERTY_HINT_RANGE, "-0.8,0.95,0.01"), "set_anisotropy", "get_anisotropy");

	ADD_GROUP("Emission", "emission_");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "emission_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_emission_color", "get_emission_color");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "emission_energy", PROPERTY_HINT_RANGE, "0.0,50.0,0.1,or_greater"), "set_emission_energy", "get_emission_energy");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "emission_threshold", PROPERTY_HINT_RANGE, "0.0,0.95,0.01"), "set_emission_threshold", "get_emission_threshold");

	ADD_GROUP("Shadow", "");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "cast_shadow"), "set_cast_shadow", "get_cast_shadow");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "receive_shadow"), "set_receive_shadow", "get_receive_shadow");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "receive_gi"), "set_receive_gi", "get_receive_gi");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "shadow_strength", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_shadow_strength", "get_shadow_strength");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "shadow_softness", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_shadow_softness", "get_shadow_softness");

	ADD_GROUP("Wind", "wind_");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR2, "wind_direction"), "set_wind_direction", "get_wind_direction");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "wind_speed", PROPERTY_HINT_RANGE, "0.0,50.0,0.1,or_greater,suffix:m/s"), "set_wind_speed", "get_wind_speed");

	BIND_ENUM_CONSTANT(PRESET_CUSTOM);
	BIND_ENUM_CONSTANT(PRESET_CLOUD);
	BIND_ENUM_CONSTANT(PRESET_SMOKE);
	BIND_ENUM_CONSTANT(PRESET_FIRE_SMOKE);
	BIND_ENUM_CONSTANT(PRESET_TOXIC_MIST);
	BIND_ENUM_CONSTANT(PRESET_STEAM);

	BIND_ENUM_CONSTANT(SHAPE_BOX);
	BIND_ENUM_CONSTANT(SHAPE_ELLIPSOID);
	BIND_ENUM_CONSTANT(SHAPE_CYLINDER);

	BIND_ENUM_CONSTANT(BLEND_ADD);
	BIND_ENUM_CONSTANT(BLEND_SUBTRACT);
}

LocalVolume3D::LocalVolume3D() {
	set_notify_transform(true);
	volume_rid = RS::get_singleton()->local_volume_create();
	_sync_params();
}

LocalVolume3D::~LocalVolume3D() {
	if (material.is_valid()) {
		material->disconnect_changed(callable_mp(this, &LocalVolume3D::_on_material_changed));
	}
	ERR_FAIL_NULL(RenderingServer::get_singleton());
	if (volume_rid.is_valid()) {
		RS::get_singleton()->free_rid(volume_rid);
	}
}
