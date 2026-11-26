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

#include "core/object/class_db.h"
#include "scene/resources/3d/volumetric_cloud.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/environment.h"
#include "servers/rendering/rendering_server.h"

void LocalVolume3D::_sync_params() {
	if (!volume_rid.is_valid()) {
		return;
	}
	Dictionary d;
	d["shape"] = int(shape);
	d["blend_mode"] = int(blend_mode);
	d["size"] = size;
	d["edge_fade"] = edge_fade;
	d["density"] = density;
	d["coverage"] = coverage;
	d["noise_scale"] = noise_scale;
	d["detail_erosion"] = detail_erosion;
	d["albedo_color"] = albedo_color;
	d["absorption"] = absorption;
	d["anisotropy"] = anisotropy;
	d["emission_color"] = emission_color;
	d["emission_energy"] = emission_energy;
	d["emission_threshold"] = emission_threshold;
	d["wind_direction"] = wind_direction;
	d["wind_speed"] = wind_speed;
	d["cast_shadow"] = cast_shadow;
	d["receive_shadow"] = receive_shadow;
	d["shadow_strength"] = shadow_strength;
	d["shadow_softness"] = shadow_softness;
	d["material"] = material.is_valid() ? material->get_rid() : RID();
	d["bake_resolution"] = bake_resolution;
	RS::get_singleton()->cloud_volume_set_parameters(volume_rid, d);
}

void LocalVolume3D::_sync_transform() {
	if (!volume_rid.is_valid() || !is_inside_tree()) {
		return;
	}
	RS::get_singleton()->cloud_volume_set_transform(volume_rid, get_global_transform());
}

void LocalVolume3D::_sync_visibility() {
	if (!volume_rid.is_valid()) {
		return;
	}
	bool vis = is_inside_tree() && is_visible_in_tree();
	RS::get_singleton()->cloud_volume_set_visible(volume_rid, vis);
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
	Dictionary d;
	d["scenario"] = scenario_rid;
	RS::get_singleton()->cloud_volume_set_parameters(volume_rid, d);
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
				RS::get_singleton()->cloud_volume_set_visible(volume_rid, false);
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
	preset = p_preset;
	switch (p_preset) {
		case PRESET_CLOUD: {
			density = 0.06f;
			coverage = 0.70f;
			detail_erosion = 0.35f;
			albedo_color = Color(1.0f, 1.0f, 1.0f, 1.0f);
			absorption = 1.0f;
			anisotropy = 0.60f;
			emission_energy = 0.0f;
			emission_threshold = 0.45f;
			shadow_strength = 0.85f;
			shadow_softness = 0.45f;
		} break;
		case PRESET_SMOKE: {
			density = 0.14f;
			coverage = 0.76f;
			detail_erosion = 0.50f;
			albedo_color = Color(0.18f, 0.19f, 0.21f, 1.0f);
			absorption = 2.2f;
			anisotropy = 0.25f;
			emission_energy = 0.0f;
			emission_threshold = 0.45f;
			shadow_strength = 0.95f;
			shadow_softness = 0.30f;
		} break;
		case PRESET_FIRE_SMOKE: {
			density = 0.16f;
			coverage = 0.75f;
			detail_erosion = 0.48f;
			albedo_color = Color(0.16f, 0.15f, 0.15f, 1.0f);
			absorption = 2.0f;
			anisotropy = 0.30f;
			emission_color = Color(1.0f, 0.38f, 0.06f, 1.0f);
			emission_energy = 8.0f;
			emission_threshold = 0.55f;
			shadow_strength = 0.92f;
			shadow_softness = 0.35f;
		} break;
		case PRESET_TOXIC_MIST: {
			density = 0.05f;
			coverage = 0.78f;
			detail_erosion = 0.30f;
			albedo_color = Color(0.32f, 0.85f, 0.38f, 1.0f);
			absorption = 0.85f;
			anisotropy = 0.45f;
			emission_color = Color(0.25f, 1.0f, 0.35f, 1.0f);
			emission_energy = 1.2f;
			emission_threshold = 0.20f;
			shadow_strength = 0.45f;
			shadow_softness = 0.70f;
		} break;
		case PRESET_STEAM: {
			density = 0.04f;
			coverage = 0.65f;
			detail_erosion = 0.25f;
			albedo_color = Color(0.95f, 0.96f, 0.98f, 1.0f);
			absorption = 0.65f;
			anisotropy = 0.72f;
			emission_energy = 0.0f;
			emission_threshold = 0.45f;
			shadow_strength = 0.35f;
			shadow_softness = 0.80f;
		} break;
		case PRESET_CUSTOM:
		default:
			break;
	}
	_sync_params();
	notify_property_list_changed();
}

LocalVolume3D::Preset LocalVolume3D::get_preset() const {
	return preset;
}

void LocalVolume3D::set_material(const Ref<Material> &p_material) {
	material = p_material;
	_sync_params();
}

Ref<Material> LocalVolume3D::get_material() const {
	return material;
}

void LocalVolume3D::set_bake_resolution(int p_resolution) {
	bake_resolution = CLAMP(p_resolution, 16, 128);
	_sync_params();
}

int LocalVolume3D::get_bake_resolution() const {
	return bake_resolution;
}

void LocalVolume3D::set_shape(Shape p_shape) {
	shape = p_shape;
	_sync_params();
	update_gizmos();
}

LocalVolume3D::Shape LocalVolume3D::get_shape() const {
	return shape;
}

void LocalVolume3D::set_blend_mode(BlendMode p_mode) {
	blend_mode = p_mode;
	_sync_params();
}

LocalVolume3D::BlendMode LocalVolume3D::get_blend_mode() const {
	return blend_mode;
}

void LocalVolume3D::set_size(const Vector3 &p_size) {
	size = Vector3(MAX(p_size.x, 0.1f), MAX(p_size.y, 0.1f), MAX(p_size.z, 0.1f));
	_sync_params();
	update_gizmos();
}

Vector3 LocalVolume3D::get_size() const {
	return size;
}

void LocalVolume3D::set_edge_fade(float p_fade) {
	edge_fade = CLAMP(p_fade, 0.01f, 1.0f);
	_sync_params();
}

float LocalVolume3D::get_edge_fade() const {
	return edge_fade;
}

void LocalVolume3D::set_density(float p_density) {
	density = MAX(p_density, 0.0f);
	preset = PRESET_CUSTOM;
	_sync_params();
}

float LocalVolume3D::get_density() const {
	return density;
}

void LocalVolume3D::set_coverage(float p_coverage) {
	coverage = CLAMP(p_coverage, 0.0f, 1.0f);
	preset = PRESET_CUSTOM;
	_sync_params();
}

float LocalVolume3D::get_coverage() const {
	return coverage;
}

void LocalVolume3D::set_noise_scale(float p_scale) {
	noise_scale = MAX(p_scale, 0.05f);
	_sync_params();
}

float LocalVolume3D::get_noise_scale() const {
	return noise_scale;
}

void LocalVolume3D::set_detail_erosion(float p_erosion) {
	detail_erosion = CLAMP(p_erosion, 0.0f, 1.0f);
	preset = PRESET_CUSTOM;
	_sync_params();
}

float LocalVolume3D::get_detail_erosion() const {
	return detail_erosion;
}

void LocalVolume3D::set_albedo_color(const Color &p_color) {
	albedo_color = p_color;
	preset = PRESET_CUSTOM;
	_sync_params();
}

Color LocalVolume3D::get_albedo_color() const {
	return albedo_color;
}

void LocalVolume3D::set_absorption(float p_absorption) {
	absorption = CLAMP(p_absorption, 0.05f, 10.0f);
	preset = PRESET_CUSTOM;
	_sync_params();
}

float LocalVolume3D::get_absorption() const {
	return absorption;
}

void LocalVolume3D::set_anisotropy(float p_anisotropy) {
	anisotropy = CLAMP(p_anisotropy, -0.8f, 0.95f);
	preset = PRESET_CUSTOM;
	_sync_params();
}

float LocalVolume3D::get_anisotropy() const {
	return anisotropy;
}

void LocalVolume3D::set_emission_color(const Color &p_color) {
	emission_color = p_color;
	preset = PRESET_CUSTOM;
	_sync_params();
}

Color LocalVolume3D::get_emission_color() const {
	return emission_color;
}

void LocalVolume3D::set_emission_energy(float p_energy) {
	emission_energy = MAX(p_energy, 0.0f);
	preset = PRESET_CUSTOM;
	_sync_params();
}

float LocalVolume3D::get_emission_energy() const {
	return emission_energy;
}

void LocalVolume3D::set_emission_threshold(float p_threshold) {
	emission_threshold = CLAMP(p_threshold, 0.0f, 0.95f);
	preset = PRESET_CUSTOM;
	_sync_params();
}

float LocalVolume3D::get_emission_threshold() const {
	return emission_threshold;
}

void LocalVolume3D::set_wind_direction(const Vector2 &p_dir) {
	wind_direction = p_dir;
	_sync_params();
}

Vector2 LocalVolume3D::get_wind_direction() const {
	return wind_direction;
}

void LocalVolume3D::set_wind_speed(float p_speed) {
	wind_speed = MAX(p_speed, 0.0f);
	_sync_params();
}

float LocalVolume3D::get_wind_speed() const {
	return wind_speed;
}

void LocalVolume3D::set_cast_shadow(bool p_enable) {
	cast_shadow = p_enable;
	_sync_params();
}

bool LocalVolume3D::get_cast_shadow() const {
	return cast_shadow;
}

void LocalVolume3D::set_receive_shadow(bool p_enable) {
	receive_shadow = p_enable;
	_sync_params();
}

bool LocalVolume3D::get_receive_shadow() const {
	return receive_shadow;
}

void LocalVolume3D::set_shadow_strength(float p_strength) {
	shadow_strength = CLAMP(p_strength, 0.0f, 1.0f);
	preset = PRESET_CUSTOM;
	_sync_params();
}

float LocalVolume3D::get_shadow_strength() const {
	return shadow_strength;
}

void LocalVolume3D::set_shadow_softness(float p_softness) {
	shadow_softness = CLAMP(p_softness, 0.0f, 1.0f);
	preset = PRESET_CUSTOM;
	_sync_params();
}

float LocalVolume3D::get_shadow_softness() const {
	return shadow_softness;
}

PackedStringArray LocalVolume3D::get_configuration_warnings() const {
	return Node3D::get_configuration_warnings();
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
	ClassDB::bind_method(D_METHOD("set_shadow_strength", "shadow_strength"), &LocalVolume3D::set_shadow_strength);
	ClassDB::bind_method(D_METHOD("get_shadow_strength"), &LocalVolume3D::get_shadow_strength);
	ClassDB::bind_method(D_METHOD("set_shadow_softness", "shadow_softness"), &LocalVolume3D::set_shadow_softness);
	ClassDB::bind_method(D_METHOD("get_shadow_softness"), &LocalVolume3D::get_shadow_softness);

	ADD_PROPERTY(PropertyInfo(Variant::INT, "preset", PROPERTY_HINT_ENUM, "Custom,Cloud,Smoke,Fire & Smoke,Toxic / Magic Mist,Steam"), "set_preset", "get_preset");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "material", PROPERTY_HINT_RESOURCE_TYPE, "FogMaterial,ShaderMaterial"), "set_material", "get_material");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "bake_resolution", PROPERTY_HINT_ENUM, "32:32,48:48,64:64,96:96,128:128"), "set_bake_resolution", "get_bake_resolution");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shape", PROPERTY_HINT_ENUM, "Box,Ellipsoid,Cylinder"), "set_shape", "get_shape");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "blend_mode", PROPERTY_HINT_ENUM, "Add,Subtract"), "set_blend_mode", "get_blend_mode");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "size", PROPERTY_HINT_NONE, "suffix:m"), "set_size", "get_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "edge_fade", PROPERTY_HINT_RANGE, "0.01,1.0,0.01"), "set_edge_fade", "get_edge_fade");

	ADD_GROUP("Appearance", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "density", PROPERTY_HINT_RANGE, "0.0,0.5,0.002,or_greater"), "set_density", "get_density");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "coverage", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_coverage", "get_coverage");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "noise_scale", PROPERTY_HINT_RANGE, "0.05,10.0,0.05,or_greater"), "set_noise_scale", "get_noise_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_erosion", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_detail_erosion", "get_detail_erosion");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "albedo_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_albedo_color", "get_albedo_color");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "absorption", PROPERTY_HINT_RANGE, "0.05,10.0,0.05,or_greater"), "set_absorption", "get_absorption");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "anisotropy", PROPERTY_HINT_RANGE, "-0.8,0.95,0.01"), "set_anisotropy", "get_anisotropy");

	ADD_GROUP("Emission", "emission_");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "emission_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_emission_color", "get_emission_color");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "emission_energy", PROPERTY_HINT_RANGE, "0.0,50.0,0.1,or_greater"), "set_emission_energy", "get_emission_energy");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "emission_threshold", PROPERTY_HINT_RANGE, "0.0,0.95,0.01"), "set_emission_threshold", "get_emission_threshold");

	ADD_GROUP("Shadow", "");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "cast_shadow"), "set_cast_shadow", "get_cast_shadow");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "receive_shadow"), "set_receive_shadow", "get_receive_shadow");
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
	volume_rid = RS::get_singleton()->cloud_volume_create();
	_sync_params();
}

LocalVolume3D::~LocalVolume3D() {
	if (volume_rid.is_valid()) {
		RS::get_singleton()->free_rid(volume_rid);
	}
}
