/**************************************************************************/
/*  cloud_volume_3d.cpp                                                   */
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

#include "cloud_volume_3d.h"

#include "core/object/class_db.h"
#include "scene/resources/3d/volumetric_cloud.h"
#include "scene/resources/3d/world_3d.h"
#include "scene/resources/environment.h"
#include "servers/rendering/rendering_server.h"

void CloudVolume3D::_sync_params() {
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
	d["wind_direction"] = wind_direction;
	d["wind_speed"] = wind_speed;
	d["cast_shadow"] = cast_shadow;
	d["shadow_strength"] = shadow_strength;
	d["shadow_softness"] = shadow_softness;
	RS::get_singleton()->cloud_volume_set_parameters(volume_rid, d);
}

void CloudVolume3D::_sync_transform() {
	if (!volume_rid.is_valid() || !is_inside_tree()) {
		return;
	}
	RS::get_singleton()->cloud_volume_set_transform(volume_rid, get_global_transform());
}

void CloudVolume3D::_sync_visibility() {
	if (!volume_rid.is_valid()) {
		return;
	}
	bool vis = is_inside_tree() && is_visible_in_tree();
	RS::get_singleton()->cloud_volume_set_visible(volume_rid, vis);
}

void CloudVolume3D::_sync_scenario(bool p_entered) {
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

void CloudVolume3D::_notification(int p_what) {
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

void CloudVolume3D::set_shape(Shape p_shape) {
	shape = p_shape;
	_sync_params();
	update_gizmos();
}

CloudVolume3D::Shape CloudVolume3D::get_shape() const {
	return shape;
}

void CloudVolume3D::set_blend_mode(BlendMode p_mode) {
	blend_mode = p_mode;
	_sync_params();
}

CloudVolume3D::BlendMode CloudVolume3D::get_blend_mode() const {
	return blend_mode;
}

void CloudVolume3D::set_size(const Vector3 &p_size) {
	size = Vector3(MAX(p_size.x, 0.1f), MAX(p_size.y, 0.1f), MAX(p_size.z, 0.1f));
	_sync_params();
	update_gizmos();
}

Vector3 CloudVolume3D::get_size() const {
	return size;
}

void CloudVolume3D::set_edge_fade(float p_fade) {
	edge_fade = CLAMP(p_fade, 0.01f, 1.0f);
	_sync_params();
}

float CloudVolume3D::get_edge_fade() const {
	return edge_fade;
}

void CloudVolume3D::set_density(float p_density) {
	density = MAX(p_density, 0.0f);
	_sync_params();
}

float CloudVolume3D::get_density() const {
	return density;
}

void CloudVolume3D::set_coverage(float p_coverage) {
	coverage = CLAMP(p_coverage, 0.0f, 1.0f);
	_sync_params();
}

float CloudVolume3D::get_coverage() const {
	return coverage;
}

void CloudVolume3D::set_noise_scale(float p_scale) {
	noise_scale = MAX(p_scale, 0.05f);
	_sync_params();
}

float CloudVolume3D::get_noise_scale() const {
	return noise_scale;
}

void CloudVolume3D::set_detail_erosion(float p_erosion) {
	detail_erosion = CLAMP(p_erosion, 0.0f, 1.0f);
	_sync_params();
}

float CloudVolume3D::get_detail_erosion() const {
	return detail_erosion;
}

void CloudVolume3D::set_albedo_color(const Color &p_color) {
	albedo_color = p_color;
	_sync_params();
}

Color CloudVolume3D::get_albedo_color() const {
	return albedo_color;
}

void CloudVolume3D::set_wind_direction(const Vector2 &p_dir) {
	wind_direction = p_dir;
	_sync_params();
}

Vector2 CloudVolume3D::get_wind_direction() const {
	return wind_direction;
}

void CloudVolume3D::set_wind_speed(float p_speed) {
	wind_speed = MAX(p_speed, 0.0f);
	_sync_params();
}

float CloudVolume3D::get_wind_speed() const {
	return wind_speed;
}

void CloudVolume3D::set_cast_shadow(bool p_enable) {
	cast_shadow = p_enable;
	_sync_params();
}

bool CloudVolume3D::get_cast_shadow() const {
	return cast_shadow;
}

void CloudVolume3D::set_shadow_strength(float p_strength) {
	shadow_strength = CLAMP(p_strength, 0.0f, 1.0f);
	_sync_params();
}

float CloudVolume3D::get_shadow_strength() const {
	return shadow_strength;
}

void CloudVolume3D::set_shadow_softness(float p_softness) {
	shadow_softness = CLAMP(p_softness, 0.0f, 1.0f);
	_sync_params();
}

float CloudVolume3D::get_shadow_softness() const {
	return shadow_softness;
}

PackedStringArray CloudVolume3D::get_configuration_warnings() const {
	PackedStringArray warnings = Node3D::get_configuration_warnings();
	bool has_enabled_cloud = false;
	if (is_inside_tree()) {
		Ref<World3D> w3d = get_world_3d();
		if (w3d.is_valid()) {
			Ref<Environment> env = w3d->get_environment();
			if (env.is_null()) {
				env = w3d->get_fallback_environment();
			}
			if (env.is_valid() && env->get_volumetric_cloud().is_valid() && env->get_volumetric_cloud()->is_enabled()) {
				has_enabled_cloud = true;
			}
		}
	}
	if (!has_enabled_cloud) {
		warnings.push_back(RTR("CloudVolume3D requires an enabled VolumetricCloud resource in the active WorldEnvironment to render.\nTip: Set VolumetricCloud.coverage or density to 0 to render only CloudVolume3D without high-altitude sky clouds."));
	}
	return warnings;
}

void CloudVolume3D::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_shape", "shape"), &CloudVolume3D::set_shape);
	ClassDB::bind_method(D_METHOD("get_shape"), &CloudVolume3D::get_shape);
	ClassDB::bind_method(D_METHOD("set_blend_mode", "blend_mode"), &CloudVolume3D::set_blend_mode);
	ClassDB::bind_method(D_METHOD("get_blend_mode"), &CloudVolume3D::get_blend_mode);
	ClassDB::bind_method(D_METHOD("set_size", "size"), &CloudVolume3D::set_size);
	ClassDB::bind_method(D_METHOD("get_size"), &CloudVolume3D::get_size);
	ClassDB::bind_method(D_METHOD("set_edge_fade", "edge_fade"), &CloudVolume3D::set_edge_fade);
	ClassDB::bind_method(D_METHOD("get_edge_fade"), &CloudVolume3D::get_edge_fade);
	ClassDB::bind_method(D_METHOD("set_density", "density"), &CloudVolume3D::set_density);
	ClassDB::bind_method(D_METHOD("get_density"), &CloudVolume3D::get_density);
	ClassDB::bind_method(D_METHOD("set_coverage", "coverage"), &CloudVolume3D::set_coverage);
	ClassDB::bind_method(D_METHOD("get_coverage"), &CloudVolume3D::get_coverage);
	ClassDB::bind_method(D_METHOD("set_noise_scale", "noise_scale"), &CloudVolume3D::set_noise_scale);
	ClassDB::bind_method(D_METHOD("get_noise_scale"), &CloudVolume3D::get_noise_scale);
	ClassDB::bind_method(D_METHOD("set_detail_erosion", "detail_erosion"), &CloudVolume3D::set_detail_erosion);
	ClassDB::bind_method(D_METHOD("get_detail_erosion"), &CloudVolume3D::get_detail_erosion);
	ClassDB::bind_method(D_METHOD("set_albedo_color", "albedo_color"), &CloudVolume3D::set_albedo_color);
	ClassDB::bind_method(D_METHOD("get_albedo_color"), &CloudVolume3D::get_albedo_color);
	ClassDB::bind_method(D_METHOD("set_wind_direction", "wind_direction"), &CloudVolume3D::set_wind_direction);
	ClassDB::bind_method(D_METHOD("get_wind_direction"), &CloudVolume3D::get_wind_direction);
	ClassDB::bind_method(D_METHOD("set_wind_speed", "wind_speed"), &CloudVolume3D::set_wind_speed);
	ClassDB::bind_method(D_METHOD("get_wind_speed"), &CloudVolume3D::get_wind_speed);
	ClassDB::bind_method(D_METHOD("set_cast_shadow", "cast_shadow"), &CloudVolume3D::set_cast_shadow);
	ClassDB::bind_method(D_METHOD("get_cast_shadow"), &CloudVolume3D::get_cast_shadow);
	ClassDB::bind_method(D_METHOD("set_shadow_strength", "shadow_strength"), &CloudVolume3D::set_shadow_strength);
	ClassDB::bind_method(D_METHOD("get_shadow_strength"), &CloudVolume3D::get_shadow_strength);
	ClassDB::bind_method(D_METHOD("set_shadow_softness", "shadow_softness"), &CloudVolume3D::set_shadow_softness);
	ClassDB::bind_method(D_METHOD("get_shadow_softness"), &CloudVolume3D::get_shadow_softness);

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

	ADD_GROUP("Shadow", "");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "cast_shadow"), "set_cast_shadow", "get_cast_shadow");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "shadow_strength", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_shadow_strength", "get_shadow_strength");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "shadow_softness", PROPERTY_HINT_RANGE, "0.0,1.0,0.01"), "set_shadow_softness", "get_shadow_softness");

	ADD_GROUP("Wind", "wind_");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR2, "wind_direction"), "set_wind_direction", "get_wind_direction");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "wind_speed", PROPERTY_HINT_RANGE, "0.0,50.0,0.1,or_greater,suffix:m/s"), "set_wind_speed", "get_wind_speed");

	BIND_ENUM_CONSTANT(SHAPE_BOX);
	BIND_ENUM_CONSTANT(SHAPE_ELLIPSOID);
	BIND_ENUM_CONSTANT(SHAPE_CYLINDER);

	BIND_ENUM_CONSTANT(BLEND_ADD);
	BIND_ENUM_CONSTANT(BLEND_SUBTRACT);
}

CloudVolume3D::CloudVolume3D() {
	set_notify_transform(true);
	volume_rid = RS::get_singleton()->cloud_volume_create();
	_sync_params();
}

CloudVolume3D::~CloudVolume3D() {
	if (volume_rid.is_valid()) {
		RS::get_singleton()->free_rid(volume_rid);
	}
}
