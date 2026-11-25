/**************************************************************************/
/*  sky_material.cpp                                                      */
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

#include "sky_material.h"

#include "core/config/engine.h"
#include "core/config/project_settings.h"
#include "core/object/class_db.h"
#include "core/version.h"
#include "scene/resources/texture.h"
#include "servers/rendering/rendering_server.h"

Mutex ProceduralSkyMaterial::shader_mutex;
RID ProceduralSkyMaterial::shader_cache[4];

void ProceduralSkyMaterial::set_sky_top_color(const Color &p_sky_top) {
	sky_top_color = p_sky_top;
	RS::get_singleton()->material_set_param(_get_material(), "sky_top_color", sky_top_color * sky_energy_multiplier);
}

Color ProceduralSkyMaterial::get_sky_top_color() const {
	return sky_top_color;
}

void ProceduralSkyMaterial::set_sky_horizon_color(const Color &p_sky_horizon) {
	sky_horizon_color = p_sky_horizon;
	RS::get_singleton()->material_set_param(_get_material(), "sky_horizon_color", sky_horizon_color * sky_energy_multiplier);
}

Color ProceduralSkyMaterial::get_sky_horizon_color() const {
	return sky_horizon_color;
}

void ProceduralSkyMaterial::set_sky_curve(float p_curve) {
	sky_curve = p_curve;
	// Actual curve passed to shader includes an ad hoc adjustment because the curve used to be
	// in calculated in angles and now uses cosines.
	RS::get_singleton()->material_set_param(_get_material(), "inv_sky_curve", 0.6 / sky_curve);
}

float ProceduralSkyMaterial::get_sky_curve() const {
	return sky_curve;
}

void ProceduralSkyMaterial::set_sky_energy_multiplier(float p_multiplier) {
	sky_energy_multiplier = p_multiplier;
	RS::get_singleton()->material_set_param(_get_material(), "sky_top_color", sky_top_color * sky_energy_multiplier);
	RS::get_singleton()->material_set_param(_get_material(), "sky_horizon_color", sky_horizon_color * sky_energy_multiplier);
	RS::get_singleton()->material_set_param(_get_material(), "sky_cover_modulate", Color(sky_cover_modulate.r, sky_cover_modulate.g, sky_cover_modulate.b, sky_cover_modulate.a * sky_energy_multiplier));
}

float ProceduralSkyMaterial::get_sky_energy_multiplier() const {
	return sky_energy_multiplier;
}

void ProceduralSkyMaterial::set_sky_cover(const Ref<Texture2D> &p_sky_cover) {
	sky_cover = p_sky_cover;

	if (p_sky_cover.is_valid()) {
		RS::get_singleton()->material_set_param(_get_material(), "sky_cover", p_sky_cover->get_rid());
	} else {
		RS::get_singleton()->material_set_param(_get_material(), "sky_cover", Variant());
	}

	_update_shader(use_debanding, sky_cover.is_valid());

	if (shader_set) {
		RS::get_singleton()->material_set_shader(_get_material(), get_shader_cache());
	}
}

Ref<Texture2D> ProceduralSkyMaterial::get_sky_cover() const {
	return sky_cover;
}

void ProceduralSkyMaterial::set_sky_cover_modulate(const Color &p_sky_cover_modulate) {
	sky_cover_modulate = p_sky_cover_modulate;
	RS::get_singleton()->material_set_param(_get_material(), "sky_cover_modulate", Color(sky_cover_modulate.r, sky_cover_modulate.g, sky_cover_modulate.b, sky_cover_modulate.a * sky_energy_multiplier));
}

Color ProceduralSkyMaterial::get_sky_cover_modulate() const {
	return sky_cover_modulate;
}

void ProceduralSkyMaterial::set_ground_bottom_color(const Color &p_ground_bottom) {
	ground_bottom_color = p_ground_bottom;
	RS::get_singleton()->material_set_param(_get_material(), "ground_bottom_color", ground_bottom_color * ground_energy_multiplier);
}

Color ProceduralSkyMaterial::get_ground_bottom_color() const {
	return ground_bottom_color;
}

void ProceduralSkyMaterial::set_ground_horizon_color(const Color &p_ground_horizon) {
	ground_horizon_color = p_ground_horizon;
	RS::get_singleton()->material_set_param(_get_material(), "ground_horizon_color", ground_horizon_color * ground_energy_multiplier);
}

Color ProceduralSkyMaterial::get_ground_horizon_color() const {
	return ground_horizon_color;
}

void ProceduralSkyMaterial::set_ground_curve(float p_curve) {
	ground_curve = p_curve;
	// Actual curve passed to shader includes an ad hoc adjustment because the curve used to be
	// in calculated in angles and now uses cosines.
	RS::get_singleton()->material_set_param(_get_material(), "inv_ground_curve", 0.6 / ground_curve);
}

float ProceduralSkyMaterial::get_ground_curve() const {
	return ground_curve;
}

void ProceduralSkyMaterial::set_ground_energy_multiplier(float p_multiplier) {
	ground_energy_multiplier = p_multiplier;
	RS::get_singleton()->material_set_param(_get_material(), "ground_bottom_color", ground_bottom_color * ground_energy_multiplier);
	RS::get_singleton()->material_set_param(_get_material(), "ground_horizon_color", ground_horizon_color * ground_energy_multiplier);
}

float ProceduralSkyMaterial::get_ground_energy_multiplier() const {
	return ground_energy_multiplier;
}

void ProceduralSkyMaterial::set_sun_angle_max(float p_angle) {
	sun_angle_max = p_angle;
	RS::get_singleton()->material_set_param(_get_material(), "sun_angle_max", Math::cos(Math::deg_to_rad(sun_angle_max)));
}

float ProceduralSkyMaterial::get_sun_angle_max() const {
	return sun_angle_max;
}

void ProceduralSkyMaterial::set_sun_curve(float p_curve) {
	sun_curve = p_curve;
	// Actual curve passed to shader includes an ad hoc adjustment because the curve used to be
	// in calculated in angles and now uses cosines.
	RS::get_singleton()->material_set_param(_get_material(), "inv_sun_curve", 1.6f / Math::pow(sun_curve, 1.4f));
}

float ProceduralSkyMaterial::get_sun_curve() const {
	return sun_curve;
}

void ProceduralSkyMaterial::set_use_debanding(bool p_use_debanding) {
	use_debanding = p_use_debanding;
	_update_shader(use_debanding, sky_cover.is_valid());
	// Only set if shader already compiled
	if (shader_set) {
		RS::get_singleton()->material_set_shader(_get_material(), get_shader_cache());
	}
}

bool ProceduralSkyMaterial::get_use_debanding() const {
	return use_debanding;
}

void ProceduralSkyMaterial::set_energy_multiplier(float p_multiplier) {
	global_energy_multiplier = p_multiplier;
	RS::get_singleton()->material_set_param(_get_material(), "exposure", global_energy_multiplier);
}

float ProceduralSkyMaterial::get_energy_multiplier() const {
	return global_energy_multiplier;
}

Shader::Mode ProceduralSkyMaterial::get_shader_mode() const {
	return Shader::MODE_SKY;
}

// Internal function to grab the current shader RID.
// Must only be called if the shader is initialized.
RID ProceduralSkyMaterial::get_shader_cache() const {
	return shader_cache[int(use_debanding) + (sky_cover.is_valid() ? 2 : 0)];
}

RID ProceduralSkyMaterial::get_rid() const {
	_update_shader(use_debanding, sky_cover.is_valid());
	if (!shader_set) {
		RS::get_singleton()->material_set_shader(_get_material(), get_shader_cache());
		shader_set = true;
	}
	return _get_material();
}

RID ProceduralSkyMaterial::get_shader_rid() const {
	_update_shader(use_debanding, sky_cover.is_valid());
	return get_shader_cache();
}

void ProceduralSkyMaterial::_validate_property(PropertyInfo &p_property) const {
	if (!Engine::get_singleton()->is_editor_hint()) {
		return;
	}
	if ((p_property.name == "sky_luminance" || p_property.name == "ground_luminance") && !GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/use_physical_light_units")) {
		p_property.usage = PROPERTY_USAGE_NO_EDITOR;
	}
}

void ProceduralSkyMaterial::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_sky_top_color", "color"), &ProceduralSkyMaterial::set_sky_top_color);
	ClassDB::bind_method(D_METHOD("get_sky_top_color"), &ProceduralSkyMaterial::get_sky_top_color);

	ClassDB::bind_method(D_METHOD("set_sky_horizon_color", "color"), &ProceduralSkyMaterial::set_sky_horizon_color);
	ClassDB::bind_method(D_METHOD("get_sky_horizon_color"), &ProceduralSkyMaterial::get_sky_horizon_color);

	ClassDB::bind_method(D_METHOD("set_sky_curve", "curve"), &ProceduralSkyMaterial::set_sky_curve);
	ClassDB::bind_method(D_METHOD("get_sky_curve"), &ProceduralSkyMaterial::get_sky_curve);

	ClassDB::bind_method(D_METHOD("set_sky_energy_multiplier", "multiplier"), &ProceduralSkyMaterial::set_sky_energy_multiplier);
	ClassDB::bind_method(D_METHOD("get_sky_energy_multiplier"), &ProceduralSkyMaterial::get_sky_energy_multiplier);

	ClassDB::bind_method(D_METHOD("set_sky_cover", "sky_cover"), &ProceduralSkyMaterial::set_sky_cover);
	ClassDB::bind_method(D_METHOD("get_sky_cover"), &ProceduralSkyMaterial::get_sky_cover);

	ClassDB::bind_method(D_METHOD("set_sky_cover_modulate", "color"), &ProceduralSkyMaterial::set_sky_cover_modulate);
	ClassDB::bind_method(D_METHOD("get_sky_cover_modulate"), &ProceduralSkyMaterial::get_sky_cover_modulate);

	ClassDB::bind_method(D_METHOD("set_ground_bottom_color", "color"), &ProceduralSkyMaterial::set_ground_bottom_color);
	ClassDB::bind_method(D_METHOD("get_ground_bottom_color"), &ProceduralSkyMaterial::get_ground_bottom_color);

	ClassDB::bind_method(D_METHOD("set_ground_horizon_color", "color"), &ProceduralSkyMaterial::set_ground_horizon_color);
	ClassDB::bind_method(D_METHOD("get_ground_horizon_color"), &ProceduralSkyMaterial::get_ground_horizon_color);

	ClassDB::bind_method(D_METHOD("set_ground_curve", "curve"), &ProceduralSkyMaterial::set_ground_curve);
	ClassDB::bind_method(D_METHOD("get_ground_curve"), &ProceduralSkyMaterial::get_ground_curve);

	ClassDB::bind_method(D_METHOD("set_ground_energy_multiplier", "energy"), &ProceduralSkyMaterial::set_ground_energy_multiplier);
	ClassDB::bind_method(D_METHOD("get_ground_energy_multiplier"), &ProceduralSkyMaterial::get_ground_energy_multiplier);

	ClassDB::bind_method(D_METHOD("set_sun_angle_max", "degrees"), &ProceduralSkyMaterial::set_sun_angle_max);
	ClassDB::bind_method(D_METHOD("get_sun_angle_max"), &ProceduralSkyMaterial::get_sun_angle_max);

	ClassDB::bind_method(D_METHOD("set_sun_curve", "curve"), &ProceduralSkyMaterial::set_sun_curve);
	ClassDB::bind_method(D_METHOD("get_sun_curve"), &ProceduralSkyMaterial::get_sun_curve);

	ClassDB::bind_method(D_METHOD("set_use_debanding", "use_debanding"), &ProceduralSkyMaterial::set_use_debanding);
	ClassDB::bind_method(D_METHOD("get_use_debanding"), &ProceduralSkyMaterial::get_use_debanding);

	ClassDB::bind_method(D_METHOD("set_energy_multiplier", "multiplier"), &ProceduralSkyMaterial::set_energy_multiplier);
	ClassDB::bind_method(D_METHOD("get_energy_multiplier"), &ProceduralSkyMaterial::get_energy_multiplier);

	ADD_GROUP("Sky", "sky_");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "sky_top_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_sky_top_color", "get_sky_top_color");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "sky_horizon_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_sky_horizon_color", "get_sky_horizon_color");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sky_curve", PROPERTY_HINT_EXP_EASING), "set_sky_curve", "get_sky_curve");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sky_energy_multiplier", PROPERTY_HINT_RANGE, "0,64,0.01"), "set_sky_energy_multiplier", "get_sky_energy_multiplier");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "sky_cover", PROPERTY_HINT_RESOURCE_TYPE, Texture2D::get_class_static()), "set_sky_cover", "get_sky_cover");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "sky_cover_modulate"), "set_sky_cover_modulate", "get_sky_cover_modulate");

	ADD_GROUP("Ground", "ground_");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "ground_bottom_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_ground_bottom_color", "get_ground_bottom_color");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "ground_horizon_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_ground_horizon_color", "get_ground_horizon_color");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "ground_curve", PROPERTY_HINT_EXP_EASING), "set_ground_curve", "get_ground_curve");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "ground_energy_multiplier", PROPERTY_HINT_RANGE, "0,64,0.01"), "set_ground_energy_multiplier", "get_ground_energy_multiplier");

	ADD_GROUP("Sun", "sun_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sun_angle_max", PROPERTY_HINT_RANGE, "0,360,0.01,degrees"), "set_sun_angle_max", "get_sun_angle_max");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sun_curve", PROPERTY_HINT_EXP_EASING), "set_sun_curve", "get_sun_curve");

	ADD_GROUP("", "");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "use_debanding"), "set_use_debanding", "get_use_debanding");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "energy_multiplier", PROPERTY_HINT_RANGE, "0,128,0.01"), "set_energy_multiplier", "get_energy_multiplier");
}

void ProceduralSkyMaterial::cleanup_shader() {
	for (int i = 0; i < 4; i++) {
		if (shader_cache[i].is_valid()) {
			RS::get_singleton()->free_rid(shader_cache[i]);
		}
	}
}

void ProceduralSkyMaterial::_update_shader(bool p_use_debanding, bool p_use_sky_cover) {
	MutexLock shader_lock(shader_mutex);
	int index = int(p_use_debanding) + int(p_use_sky_cover) * 2;
	if (shader_cache[index].is_null()) {
		shader_cache[index] = RS::get_singleton()->shader_create();

		// Add a comment to describe the shader origin (useful when converting to ShaderMaterial).
		RS::get_singleton()->shader_set_code(shader_cache[index], vformat(R"(
// NOTE: Shader automatically converted from )" GODOT_VERSION_NAME " " GODOT_VERSION_FULL_CONFIG R"('s ProceduralSkyMaterial.

shader_type sky;
%s

uniform vec4 sky_top_color : source_color = vec4(0.385, 0.454, 0.55, 1.0);
uniform vec4 sky_horizon_color : source_color = vec4(0.646, 0.656, 0.67, 1.0);
uniform float inv_sky_curve : hint_range(1, 100) = 4.0;
uniform vec4 ground_bottom_color : source_color = vec4(0.2, 0.169, 0.133, 1.0);
uniform vec4 ground_horizon_color : source_color = vec4(0.646, 0.656, 0.67, 1.0);
uniform float inv_ground_curve : hint_range(1, 100) = 30.0;
uniform float sun_angle_max = 0.877;
uniform float inv_sun_curve : hint_range(1, 100) = 22.78;
uniform float exposure : hint_range(0, 128) = 1.0;

uniform sampler2D sky_cover : filter_linear, source_color, hint_default_black;
uniform vec4 sky_cover_modulate : source_color = vec4(1.0, 1.0, 1.0, 1.0);

void sky() {
	float v_angle = clamp(EYEDIR.y, -1.0, 1.0);
	vec3 sky = mix(sky_top_color.rgb, sky_horizon_color.rgb, clamp(pow(1.0 - v_angle, inv_sky_curve), 0.0, 1.0));

	if (LIGHT0_ENABLED) {
		float sun_angle = dot(LIGHT0_DIRECTION, EYEDIR);
		float sun_size = cos(LIGHT0_SIZE);
		if (sun_angle > sun_size) {
			sky = LIGHT0_COLOR * LIGHT0_ENERGY;
		} else if (sun_angle > sun_angle_max) {
			float c2 = (sun_size - sun_angle) / (sun_size - sun_angle_max);
			sky = mix(sky, LIGHT0_COLOR * LIGHT0_ENERGY, clamp(pow(1.0 - c2, inv_sun_curve), 0.0, 1.0));
		}
	}

	if (LIGHT1_ENABLED) {
		float sun_angle = dot(LIGHT1_DIRECTION, EYEDIR);
		float sun_size = cos(LIGHT1_SIZE);
		if (sun_angle > sun_size) {
			sky = LIGHT1_COLOR * LIGHT1_ENERGY;
		} else if (sun_angle > sun_angle_max) {
			float c2 = (sun_size - sun_angle) / (sun_size - sun_angle_max);
			sky = mix(sky, LIGHT1_COLOR * LIGHT1_ENERGY, clamp(pow(1.0 - c2, inv_sun_curve), 0.0, 1.0));
		}
	}

	if (LIGHT2_ENABLED) {
		float sun_angle = dot(LIGHT2_DIRECTION, EYEDIR);
		float sun_size = cos(LIGHT2_SIZE);
		if (sun_angle > sun_size) {
			sky = LIGHT2_COLOR * LIGHT2_ENERGY;
		} else if (sun_angle > sun_angle_max) {
			float c2 = (sun_size - sun_angle) / (sun_size - sun_angle_max);
			sky = mix(sky, LIGHT2_COLOR * LIGHT2_ENERGY, clamp(pow(1.0 - c2, inv_sun_curve), 0.0, 1.0));
		}
	}

	if (LIGHT3_ENABLED) {
		float sun_angle = dot(LIGHT3_DIRECTION, EYEDIR);
		float sun_size = cos(LIGHT3_SIZE);
		if (sun_angle > sun_size) {
			sky = LIGHT3_COLOR * LIGHT3_ENERGY;
		} else if (sun_angle > sun_angle_max) {
			float c2 = (sun_size - sun_angle) / (sun_size - sun_angle_max);
			sky = mix(sky, LIGHT3_COLOR * LIGHT3_ENERGY, clamp(pow(1.0 - c2, inv_sun_curve), 0.0, 1.0));
		}
	}

	%s
	%s
	vec3 ground = mix(ground_bottom_color.rgb, ground_horizon_color.rgb, clamp(pow(1.0 + v_angle, inv_ground_curve), 0.0, 1.0));

	COLOR = mix(ground, sky, step(0.0, EYEDIR.y)) * exposure;
}
)",
																		  p_use_debanding ? "render_mode use_debanding;" : "", p_use_sky_cover ? "vec4 sky_cover_texture = texture(sky_cover, SKY_COORDS);" : "", p_use_sky_cover ? "sky += (sky_cover_texture.rgb * sky_cover_modulate.rgb) * sky_cover_texture.a * sky_cover_modulate.a;" : ""));
	}
}

ProceduralSkyMaterial::ProceduralSkyMaterial() {
	_set_material(RS::get_singleton()->material_create());
	set_sky_top_color(Color(0.385, 0.454, 0.55));
	set_sky_horizon_color(Color(0.6463, 0.6558, 0.6708));
	set_sky_curve(0.15);
	set_sky_energy_multiplier(1.0);
	set_sky_cover_modulate(Color(1, 1, 1));

	set_ground_bottom_color(Color(0.2, 0.169, 0.133));
	set_ground_horizon_color(Color(0.6463, 0.6558, 0.6708));
	set_ground_curve(0.02);
	set_ground_energy_multiplier(1.0);

	set_sun_angle_max(30.0);
	set_sun_curve(0.15);
	set_use_debanding(true);
	set_energy_multiplier(1.0);
}

ProceduralSkyMaterial::~ProceduralSkyMaterial() {
}

/////////////////////////////////////////
/* PanoramaSkyMaterial */

void PanoramaSkyMaterial::set_panorama(const Ref<Texture2D> &p_panorama) {
	panorama = p_panorama;
	if (p_panorama.is_valid()) {
		RS::get_singleton()->material_set_param(_get_material(), "source_panorama", p_panorama->get_rid());
	} else {
		RS::get_singleton()->material_set_param(_get_material(), "source_panorama", Variant());
	}
}

Ref<Texture2D> PanoramaSkyMaterial::get_panorama() const {
	return panorama;
}

void PanoramaSkyMaterial::set_filtering_enabled(bool p_enabled) {
	filter = p_enabled;
	notify_property_list_changed();
	_update_shader(filter);
	// Only set if shader already compiled
	if (shader_set) {
		RS::get_singleton()->material_set_shader(_get_material(), shader_cache[int(filter)]);
	}
}

bool PanoramaSkyMaterial::is_filtering_enabled() const {
	return filter;
}

void PanoramaSkyMaterial::set_energy_multiplier(float p_multiplier) {
	energy_multiplier = p_multiplier;
	RS::get_singleton()->material_set_param(_get_material(), "exposure", energy_multiplier);
}

float PanoramaSkyMaterial::get_energy_multiplier() const {
	return energy_multiplier;
}

Shader::Mode PanoramaSkyMaterial::get_shader_mode() const {
	return Shader::MODE_SKY;
}

RID PanoramaSkyMaterial::get_rid() const {
	_update_shader(filter);
	if (!shader_set) {
		RS::get_singleton()->material_set_shader(_get_material(), shader_cache[int(filter)]);
		shader_set = true;
	}
	return _get_material();
}

RID PanoramaSkyMaterial::get_shader_rid() const {
	_update_shader(filter);
	return shader_cache[int(filter)];
}

void PanoramaSkyMaterial::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_panorama", "texture"), &PanoramaSkyMaterial::set_panorama);
	ClassDB::bind_method(D_METHOD("get_panorama"), &PanoramaSkyMaterial::get_panorama);

	ClassDB::bind_method(D_METHOD("set_filtering_enabled", "enabled"), &PanoramaSkyMaterial::set_filtering_enabled);
	ClassDB::bind_method(D_METHOD("is_filtering_enabled"), &PanoramaSkyMaterial::is_filtering_enabled);

	ClassDB::bind_method(D_METHOD("set_energy_multiplier", "multiplier"), &PanoramaSkyMaterial::set_energy_multiplier);
	ClassDB::bind_method(D_METHOD("get_energy_multiplier"), &PanoramaSkyMaterial::get_energy_multiplier);

	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "panorama", PROPERTY_HINT_RESOURCE_TYPE, Texture2D::get_class_static()), "set_panorama", "get_panorama");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "filter"), "set_filtering_enabled", "is_filtering_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "energy_multiplier", PROPERTY_HINT_RANGE, "0,128,0.01"), "set_energy_multiplier", "get_energy_multiplier");
}

Mutex PanoramaSkyMaterial::shader_mutex;
RID PanoramaSkyMaterial::shader_cache[2];

void PanoramaSkyMaterial::cleanup_shader() {
	for (int i = 0; i < 2; i++) {
		if (shader_cache[i].is_valid()) {
			RS::get_singleton()->free_rid(shader_cache[i]);
		}
	}
}

void PanoramaSkyMaterial::_update_shader(bool p_filter) {
	MutexLock shader_lock(shader_mutex);
	int index = int(p_filter);
	if (shader_cache[index].is_null()) {
		shader_cache[index] = RS::get_singleton()->shader_create();

		// Add a comment to describe the shader origin (useful when converting to ShaderMaterial).
		RS::get_singleton()->shader_set_code(shader_cache[index], vformat(R"(
// NOTE: Shader automatically converted from )" GODOT_VERSION_NAME " " GODOT_VERSION_FULL_CONFIG R"('s PanoramaSkyMaterial.

shader_type sky;

uniform sampler2D source_panorama : %s, source_color, hint_default_black;
uniform float exposure : hint_range(0, 128) = 1.0;

void sky() {
	COLOR = texture(source_panorama, SKY_COORDS).rgb * exposure;
}
)",
																		  p_filter ? "filter_linear" : "filter_nearest"));
	}
}

PanoramaSkyMaterial::PanoramaSkyMaterial() {
	_set_material(RS::get_singleton()->material_create());
	set_energy_multiplier(1.0);
}

PanoramaSkyMaterial::~PanoramaSkyMaterial() {
}

//////////////////////////////////
/* PhysicalSkyMaterial */

void PhysicalSkyMaterial::set_rayleigh_coefficient(float p_rayleigh) {
	rayleigh = p_rayleigh;
	RS::get_singleton()->material_set_param(_get_material(), "rayleigh", rayleigh);
}

float PhysicalSkyMaterial::get_rayleigh_coefficient() const {
	return rayleigh;
}

void PhysicalSkyMaterial::set_rayleigh_color(Color p_rayleigh_color) {
	rayleigh_color = p_rayleigh_color;
	RS::get_singleton()->material_set_param(_get_material(), "rayleigh_color", rayleigh_color);
}

Color PhysicalSkyMaterial::get_rayleigh_color() const {
	return rayleigh_color;
}

void PhysicalSkyMaterial::set_mie_coefficient(float p_mie) {
	mie = p_mie;
	RS::get_singleton()->material_set_param(_get_material(), "mie", mie);
}

float PhysicalSkyMaterial::get_mie_coefficient() const {
	return mie;
}

void PhysicalSkyMaterial::set_mie_eccentricity(float p_eccentricity) {
	mie_eccentricity = p_eccentricity;
	RS::get_singleton()->material_set_param(_get_material(), "mie_eccentricity", mie_eccentricity);
}

float PhysicalSkyMaterial::get_mie_eccentricity() const {
	return mie_eccentricity;
}

void PhysicalSkyMaterial::set_mie_color(Color p_mie_color) {
	mie_color = p_mie_color;
	RS::get_singleton()->material_set_param(_get_material(), "mie_color", mie_color);
}

Color PhysicalSkyMaterial::get_mie_color() const {
	return mie_color;
}

void PhysicalSkyMaterial::set_turbidity(float p_turbidity) {
	turbidity = p_turbidity;
	RS::get_singleton()->material_set_param(_get_material(), "turbidity", turbidity);
}

float PhysicalSkyMaterial::get_turbidity() const {
	return turbidity;
}

void PhysicalSkyMaterial::set_sun_disk_scale(float p_sun_disk_scale) {
	sun_disk_scale = p_sun_disk_scale;
	RS::get_singleton()->material_set_param(_get_material(), "sun_disk_scale", sun_disk_scale);
}

float PhysicalSkyMaterial::get_sun_disk_scale() const {
	return sun_disk_scale;
}

void PhysicalSkyMaterial::set_ground_color(Color p_ground_color) {
	ground_color = p_ground_color;
	RS::get_singleton()->material_set_param(_get_material(), "ground_color", ground_color);
}

Color PhysicalSkyMaterial::get_ground_color() const {
	return ground_color;
}

void PhysicalSkyMaterial::set_energy_multiplier(float p_multiplier) {
	energy_multiplier = p_multiplier;
	RS::get_singleton()->material_set_param(_get_material(), "exposure", energy_multiplier);
}

float PhysicalSkyMaterial::get_energy_multiplier() const {
	return energy_multiplier;
}

void PhysicalSkyMaterial::set_use_debanding(bool p_use_debanding) {
	use_debanding = p_use_debanding;
	_update_shader(use_debanding, night_sky.is_valid());
	// Only set if shader already compiled
	if (shader_set) {
		RS::get_singleton()->material_set_shader(_get_material(), get_shader_cache());
	}
}

bool PhysicalSkyMaterial::get_use_debanding() const {
	return use_debanding;
}

void PhysicalSkyMaterial::set_night_sky(const Ref<Texture2D> &p_night_sky) {
	night_sky = p_night_sky;
	if (p_night_sky.is_valid()) {
		RS::get_singleton()->material_set_param(_get_material(), "night_sky", p_night_sky->get_rid());
	} else {
		RS::get_singleton()->material_set_param(_get_material(), "night_sky", Variant());
	}

	_update_shader(use_debanding, night_sky.is_valid());

	if (shader_set) {
		RS::get_singleton()->material_set_shader(_get_material(), get_shader_cache());
	}
}

Ref<Texture2D> PhysicalSkyMaterial::get_night_sky() const {
	return night_sky;
}

Shader::Mode PhysicalSkyMaterial::get_shader_mode() const {
	return Shader::MODE_SKY;
}

// Internal function to grab the current shader RID.
// Must only be called if the shader is initialized.
RID PhysicalSkyMaterial::get_shader_cache() const {
	return shader_cache[int(use_debanding) + (night_sky.is_valid() ? 2 : 0)];
}

RID PhysicalSkyMaterial::get_rid() const {
	_update_shader(use_debanding, night_sky.is_valid());
	if (!shader_set) {
		RS::get_singleton()->material_set_shader(_get_material(), get_shader_cache());
		shader_set = true;
	}
	return _get_material();
}

RID PhysicalSkyMaterial::get_shader_rid() const {
	_update_shader(use_debanding, night_sky.is_valid());
	return get_shader_cache();
}

void PhysicalSkyMaterial::_validate_property(PropertyInfo &p_property) const {
	if (!Engine::get_singleton()->is_editor_hint()) {
		return;
	}
	if (p_property.name == "exposure_value" && !GLOBAL_GET_CACHED(bool, "rendering/lights_and_shadows/use_physical_light_units")) {
		p_property.usage = PROPERTY_USAGE_NO_EDITOR;
	}
}

Mutex PhysicalSkyMaterial::shader_mutex;
RID PhysicalSkyMaterial::shader_cache[4];

void PhysicalSkyMaterial::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_rayleigh_coefficient", "rayleigh"), &PhysicalSkyMaterial::set_rayleigh_coefficient);
	ClassDB::bind_method(D_METHOD("get_rayleigh_coefficient"), &PhysicalSkyMaterial::get_rayleigh_coefficient);

	ClassDB::bind_method(D_METHOD("set_rayleigh_color", "color"), &PhysicalSkyMaterial::set_rayleigh_color);
	ClassDB::bind_method(D_METHOD("get_rayleigh_color"), &PhysicalSkyMaterial::get_rayleigh_color);

	ClassDB::bind_method(D_METHOD("set_mie_coefficient", "mie"), &PhysicalSkyMaterial::set_mie_coefficient);
	ClassDB::bind_method(D_METHOD("get_mie_coefficient"), &PhysicalSkyMaterial::get_mie_coefficient);

	ClassDB::bind_method(D_METHOD("set_mie_eccentricity", "eccentricity"), &PhysicalSkyMaterial::set_mie_eccentricity);
	ClassDB::bind_method(D_METHOD("get_mie_eccentricity"), &PhysicalSkyMaterial::get_mie_eccentricity);

	ClassDB::bind_method(D_METHOD("set_mie_color", "color"), &PhysicalSkyMaterial::set_mie_color);
	ClassDB::bind_method(D_METHOD("get_mie_color"), &PhysicalSkyMaterial::get_mie_color);

	ClassDB::bind_method(D_METHOD("set_turbidity", "turbidity"), &PhysicalSkyMaterial::set_turbidity);
	ClassDB::bind_method(D_METHOD("get_turbidity"), &PhysicalSkyMaterial::get_turbidity);

	ClassDB::bind_method(D_METHOD("set_sun_disk_scale", "scale"), &PhysicalSkyMaterial::set_sun_disk_scale);
	ClassDB::bind_method(D_METHOD("get_sun_disk_scale"), &PhysicalSkyMaterial::get_sun_disk_scale);

	ClassDB::bind_method(D_METHOD("set_ground_color", "color"), &PhysicalSkyMaterial::set_ground_color);
	ClassDB::bind_method(D_METHOD("get_ground_color"), &PhysicalSkyMaterial::get_ground_color);

	ClassDB::bind_method(D_METHOD("set_energy_multiplier", "multiplier"), &PhysicalSkyMaterial::set_energy_multiplier);
	ClassDB::bind_method(D_METHOD("get_energy_multiplier"), &PhysicalSkyMaterial::get_energy_multiplier);

	ClassDB::bind_method(D_METHOD("set_use_debanding", "use_debanding"), &PhysicalSkyMaterial::set_use_debanding);
	ClassDB::bind_method(D_METHOD("get_use_debanding"), &PhysicalSkyMaterial::get_use_debanding);

	ClassDB::bind_method(D_METHOD("set_night_sky", "night_sky"), &PhysicalSkyMaterial::set_night_sky);
	ClassDB::bind_method(D_METHOD("get_night_sky"), &PhysicalSkyMaterial::get_night_sky);

	ADD_GROUP("Rayleigh", "rayleigh_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rayleigh_coefficient", PROPERTY_HINT_RANGE, "0,64,0.01"), "set_rayleigh_coefficient", "get_rayleigh_coefficient");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "rayleigh_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_rayleigh_color", "get_rayleigh_color");

	ADD_GROUP("Mie", "mie_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "mie_coefficient", PROPERTY_HINT_RANGE, "0,1,0.001"), "set_mie_coefficient", "get_mie_coefficient");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "mie_eccentricity", PROPERTY_HINT_RANGE, "-1,1,0.01"), "set_mie_eccentricity", "get_mie_eccentricity");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "mie_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_mie_color", "get_mie_color");

	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "turbidity", PROPERTY_HINT_RANGE, "0,1000,0.01"), "set_turbidity", "get_turbidity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sun_disk_scale", PROPERTY_HINT_RANGE, "0,360,0.01"), "set_sun_disk_scale", "get_sun_disk_scale");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "ground_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_ground_color", "get_ground_color");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "energy_multiplier", PROPERTY_HINT_RANGE, "0,128,0.01"), "set_energy_multiplier", "get_energy_multiplier");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "use_debanding"), "set_use_debanding", "get_use_debanding");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "night_sky", PROPERTY_HINT_RESOURCE_TYPE, Texture2D::get_class_static()), "set_night_sky", "get_night_sky");
}

void PhysicalSkyMaterial::cleanup_shader() {
	for (int i = 0; i < 4; i++) {
		if (shader_cache[i].is_valid()) {
			RS::get_singleton()->free_rid(shader_cache[i]);
		}
	}
}

void PhysicalSkyMaterial::_update_shader(bool p_use_debanding, bool p_use_night_sky) {
	MutexLock shader_lock(shader_mutex);
	int index = int(p_use_debanding) + int(p_use_night_sky) * 2;
	if (shader_cache[index].is_null()) {
		shader_cache[index] = RS::get_singleton()->shader_create();

		// Add a comment to describe the shader origin (useful when converting to ShaderMaterial).
		RS::get_singleton()->shader_set_code(shader_cache[index], vformat(R"(
// NOTE: Shader automatically converted from )" GODOT_VERSION_NAME " " GODOT_VERSION_FULL_CONFIG R"('s PhysicalSkyMaterial.

shader_type sky;
%s

uniform float rayleigh : hint_range(0, 64) = 2.0;
uniform vec4 rayleigh_color : source_color = vec4(0.3, 0.405, 0.6, 1.0);
uniform float mie : hint_range(0, 1) = 0.005;
uniform float mie_eccentricity : hint_range(-1, 1) = 0.8;
uniform vec4 mie_color : source_color = vec4(0.69, 0.729, 0.812, 1.0);

uniform float turbidity : hint_range(0, 1000) = 10.0;
uniform float sun_disk_scale : hint_range(0, 360) = 1.0;
uniform vec4 ground_color : source_color = vec4(0.1, 0.07, 0.034, 1.0);
uniform float exposure : hint_range(0, 128) = 1.0;

uniform sampler2D night_sky : filter_linear, source_color, hint_default_black;

const vec3 UP = vec3( 0.0, 1.0, 0.0 );

// Optical length at zenith for molecules.
const float rayleigh_zenith_size = 8.4e3;
const float mie_zenith_size = 1.25e3;

float henyey_greenstein(float cos_theta, float g) {
	const float k = 0.0795774715459;
	return k * (1.0 - g * g) / (pow(1.0 + g * g - 2.0 * g * cos_theta, 1.5));
}

void sky() {
	if (LIGHT0_ENABLED) {
		float zenith_angle = clamp( dot(UP, normalize(LIGHT0_DIRECTION)), -1.0, 1.0 );
		float sun_energy = max(0.0, 0.757 * zenith_angle) * LIGHT0_ENERGY;
		float sun_fade = 1.0 - clamp(1.0 - exp(LIGHT0_DIRECTION.y), 0.0, 1.0);

		// Rayleigh coefficients.
		float rayleigh_coefficient = rayleigh - ( 1.0 * ( 1.0 - sun_fade ) );
		vec3 rayleigh_beta = rayleigh_coefficient * rayleigh_color.rgb * 0.0001;
		// mie coefficients from Preetham
		vec3 mie_beta = turbidity * mie * mie_color.rgb * 0.000434;

		// Optical length.
		float zenith = max(0.0, dot(UP, EYEDIR));
		float optical_mass = 1.0 / (zenith + 0.15 * pow(3.885 + 54.5 * zenith, -1.253));
		float rayleigh_scatter = rayleigh_zenith_size * optical_mass;
		float mie_scatter = mie_zenith_size * optical_mass;

		// Light extinction based on thickness of atmosphere.
		vec3 extinction = exp(-(rayleigh_beta * rayleigh_scatter + mie_beta * mie_scatter));

		// In scattering.
		float cos_theta = dot(EYEDIR, normalize(LIGHT0_DIRECTION));

		float rayleigh_phase = (3.0 / (16.0 * PI)) * (1.0 + pow(cos_theta * 0.5 + 0.5, 2.0));
		vec3 betaRTheta = rayleigh_beta * rayleigh_phase;

		float mie_phase = henyey_greenstein(cos_theta, mie_eccentricity);
		vec3 betaMTheta = mie_beta * mie_phase;

		vec3 Lin = pow(sun_energy * ((betaRTheta + betaMTheta) / (rayleigh_beta + mie_beta)) * (1.0 - extinction), vec3(1.5));
		// Hack from https://github.com/mrdoob/three.js/blob/master/examples/jsm/objects/Sky.js
		Lin *= mix(vec3(1.0), pow(sun_energy * ((betaRTheta + betaMTheta) / (rayleigh_beta + mie_beta)) * extinction, vec3(0.5)), clamp(pow(1.0 - zenith_angle, 5.0), 0.0, 1.0));

		// Hack in the ground color.
		Lin  *= mix(ground_color.rgb, vec3(1.0), smoothstep(-0.1, 0.1, dot(UP, EYEDIR)));

		// Solar disk and out-scattering.
		float sunAngularDiameterCos = cos(LIGHT0_SIZE * sun_disk_scale);
		float sunAngularDiameterCos2 = cos(LIGHT0_SIZE * sun_disk_scale * 0.5);
		float sundisk = smoothstep(sunAngularDiameterCos, sunAngularDiameterCos2, cos_theta);
		vec3 L0 = (sun_energy * extinction) * sundisk * LIGHT0_COLOR;
		%s

		vec3 color = Lin + L0;
		COLOR = pow(color, vec3(1.0 / (1.2 + (1.2 * sun_fade))));
		COLOR *= exposure;
	} else {
		// There is no sun, so display night_sky and nothing else.
		%s
		COLOR *= exposure;
	}
}
)",
																		  p_use_debanding ? "render_mode use_debanding;" : "", p_use_night_sky ? "L0 += texture(night_sky, SKY_COORDS).xyz * extinction;" : "", p_use_night_sky ? "COLOR = texture(night_sky, SKY_COORDS).xyz;" : ""));
	}
}

PhysicalSkyMaterial::PhysicalSkyMaterial() {
	_set_material(RS::get_singleton()->material_create());
	set_rayleigh_coefficient(2.0);
	set_rayleigh_color(Color(0.3, 0.405, 0.6));
	set_mie_coefficient(0.005);
	set_mie_eccentricity(0.8);
	set_mie_color(Color(0.69, 0.729, 0.812));
	set_turbidity(10.0);
	set_sun_disk_scale(1.0);
	set_ground_color(Color(0.1, 0.07, 0.034));
	set_energy_multiplier(1.0);
	set_use_debanding(true);
}

PhysicalSkyMaterial::~PhysicalSkyMaterial() {
}

//////////////////////////////////////////////////////
/* AtmosphereSkyMaterial */

Mutex AtmosphereSkyMaterial::shader_mutex;
RID AtmosphereSkyMaterial::shader_cache[8];

void AtmosphereSkyMaterial::_sync_atmosphere_params() const {
	if (!RS::get_singleton()) {
		return;
	}
	Dictionary d;
	d["rayleigh_scale"] = rayleigh_scale;
	d["rayleigh_tint"] = rayleigh_tint;
	d["rayleigh_height_scale_km"] = rayleigh_height_scale_km;
	d["mie_scale"] = mie_scale;
	d["mie_anisotropy"] = mie_anisotropy;
	d["mie_tint"] = mie_tint;
	d["mie_height_scale_km"] = mie_height_scale_km;
	d["ozone_density"] = ozone_density;
	d["multi_scatter_factor"] = multi_scatter_factor;
	d["ground_albedo"] = ground_albedo;
	d["min_lut_altitude_m"] = min_lut_altitude;
	d["altitude_scale"] = altitude_scale;
	d["twilight_exposure_boost"] = twilight_exposure_boost;
	d["twilight_tint"] = twilight_tint;
	d["overcast_amount"] = overcast_amount;
	d["overcast_min_brightness"] = overcast_min_brightness;
	RS::get_singleton()->atmosphere_set_parameters(d);
	params_synced = true;
}

void AtmosphereSkyMaterial::_bind_atmosphere_luts() const {
	if (luts_bound || !RS::get_singleton()) {
		return;
	}
	RID sky_lut = RS::get_singleton()->atmosphere_get_sky_lut_texture();
	RID trans_lut = RS::get_singleton()->atmosphere_get_transmittance_lut_texture();
	if (sky_lut.is_valid()) {
		RS::get_singleton()->material_set_param(_get_material(), "atmosphere_sky_lut", sky_lut);
	}
	if (trans_lut.is_valid()) {
		RS::get_singleton()->material_set_param(_get_material(), "atmosphere_transmittance_lut", trans_lut);
	}
	if (sky_lut.is_valid() && trans_lut.is_valid()) {
		luts_bound = true;
	}
}

void AtmosphereSkyMaterial::set_rayleigh_scale(float p_val) {
	rayleigh_scale = p_val;
	_sync_atmosphere_params();
}
float AtmosphereSkyMaterial::get_rayleigh_scale() const { return rayleigh_scale; }

void AtmosphereSkyMaterial::set_rayleigh_tint(Color p_color) {
	rayleigh_tint = p_color;
	_sync_atmosphere_params();
}
Color AtmosphereSkyMaterial::get_rayleigh_tint() const { return rayleigh_tint; }

void AtmosphereSkyMaterial::set_rayleigh_height_scale_km(float p_val) {
	rayleigh_height_scale_km = p_val;
	_sync_atmosphere_params();
}
float AtmosphereSkyMaterial::get_rayleigh_height_scale_km() const { return rayleigh_height_scale_km; }

void AtmosphereSkyMaterial::set_mie_scale(float p_val) {
	mie_scale = p_val;
	_sync_atmosphere_params();
}
float AtmosphereSkyMaterial::get_mie_scale() const { return mie_scale; }

void AtmosphereSkyMaterial::set_mie_anisotropy(float p_val) {
	mie_anisotropy = p_val;
	_sync_atmosphere_params();
}
float AtmosphereSkyMaterial::get_mie_anisotropy() const { return mie_anisotropy; }

void AtmosphereSkyMaterial::set_mie_tint(Color p_color) {
	mie_tint = p_color;
	_sync_atmosphere_params();
}
Color AtmosphereSkyMaterial::get_mie_tint() const { return mie_tint; }

void AtmosphereSkyMaterial::set_mie_height_scale_km(float p_val) {
	mie_height_scale_km = p_val;
	_sync_atmosphere_params();
}
float AtmosphereSkyMaterial::get_mie_height_scale_km() const { return mie_height_scale_km; }

void AtmosphereSkyMaterial::set_ozone_density(float p_val) {
	ozone_density = p_val;
	_sync_atmosphere_params();
}
float AtmosphereSkyMaterial::get_ozone_density() const { return ozone_density; }

void AtmosphereSkyMaterial::set_multi_scatter_factor(float p_val) {
	multi_scatter_factor = p_val;
	_sync_atmosphere_params();
}
float AtmosphereSkyMaterial::get_multi_scatter_factor() const { return multi_scatter_factor; }

void AtmosphereSkyMaterial::set_ground_albedo(Color p_color) {
	ground_albedo = p_color;
	RS::get_singleton()->material_set_param(_get_material(), "ground_albedo", ground_albedo);
	_sync_atmosphere_params();
}
Color AtmosphereSkyMaterial::get_ground_albedo() const { return ground_albedo; }

void AtmosphereSkyMaterial::set_min_lut_altitude(float p_val) {
	min_lut_altitude = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "min_lut_altitude", min_lut_altitude);
	_sync_atmosphere_params();
}
float AtmosphereSkyMaterial::get_min_lut_altitude() const { return min_lut_altitude; }

void AtmosphereSkyMaterial::set_altitude_scale(float p_val) {
	altitude_scale = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "altitude_scale", altitude_scale);
	_sync_atmosphere_params();
}
float AtmosphereSkyMaterial::get_altitude_scale() const { return altitude_scale; }

void AtmosphereSkyMaterial::set_twilight_exposure_boost(float p_val) {
	twilight_exposure_boost = p_val;
	_sync_atmosphere_params();
}
float AtmosphereSkyMaterial::get_twilight_exposure_boost() const { return twilight_exposure_boost; }

void AtmosphereSkyMaterial::set_twilight_tint(Color p_color) {
	twilight_tint = p_color;
	_sync_atmosphere_params();
}
Color AtmosphereSkyMaterial::get_twilight_tint() const { return twilight_tint; }

void AtmosphereSkyMaterial::set_overcast_amount(float p_val) {
	overcast_amount = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "overcast_amount", overcast_amount);
	_sync_atmosphere_params();
}
float AtmosphereSkyMaterial::get_overcast_amount() const { return overcast_amount; }

void AtmosphereSkyMaterial::set_overcast_min_brightness(float p_val) {
	overcast_min_brightness = p_val;
	_sync_atmosphere_params();
}
float AtmosphereSkyMaterial::get_overcast_min_brightness() const { return overcast_min_brightness; }

void AtmosphereSkyMaterial::set_sun_disk_scale(float p_val) {
	sun_disk_scale = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "sun_disk_scale", sun_disk_scale);
}
float AtmosphereSkyMaterial::get_sun_disk_scale() const { return sun_disk_scale; }

void AtmosphereSkyMaterial::set_sun_glow_intensity(float p_val) {
	sun_glow_intensity = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "sun_glow_intensity", sun_glow_intensity);
}
float AtmosphereSkyMaterial::get_sun_glow_intensity() const { return sun_glow_intensity; }

void AtmosphereSkyMaterial::set_energy_multiplier(float p_val) {
	energy_multiplier = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "energy_multiplier", energy_multiplier);
}
float AtmosphereSkyMaterial::get_energy_multiplier() const { return energy_multiplier; }

void AtmosphereSkyMaterial::set_use_debanding(bool p_enabled) {
	use_debanding = p_enabled;
	_update_shader(use_debanding, star_texture.is_valid(), moon_texture.is_valid());
	if (shader_set) {
		RS::get_singleton()->material_set_shader(_get_material(), get_shader_cache());
	}
}
bool AtmosphereSkyMaterial::get_use_debanding() const { return use_debanding; }

void AtmosphereSkyMaterial::set_night_zenith_color(Color p_color) {
	night_zenith_color = p_color;
	RS::get_singleton()->material_set_param(_get_material(), "night_zenith_color", night_zenith_color);
}
Color AtmosphereSkyMaterial::get_night_zenith_color() const { return night_zenith_color; }

void AtmosphereSkyMaterial::set_night_horizon_color(Color p_color) {
	night_horizon_color = p_color;
	RS::get_singleton()->material_set_param(_get_material(), "night_horizon_color", night_horizon_color);
}
Color AtmosphereSkyMaterial::get_night_horizon_color() const { return night_horizon_color; }

void AtmosphereSkyMaterial::set_night_energy(float p_val) {
	night_energy = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "night_energy", night_energy);
}
float AtmosphereSkyMaterial::get_night_energy() const { return night_energy; }

void AtmosphereSkyMaterial::set_star_density(float p_val) {
	star_density = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "star_density", star_density);
}
float AtmosphereSkyMaterial::get_star_density() const { return star_density; }

void AtmosphereSkyMaterial::set_star_brightness(float p_val) {
	star_brightness = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "star_brightness", star_brightness);
}
float AtmosphereSkyMaterial::get_star_brightness() const { return star_brightness; }

void AtmosphereSkyMaterial::set_star_color_variation(float p_val) {
	star_color_variation = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "star_color_variation", star_color_variation);
}
float AtmosphereSkyMaterial::get_star_color_variation() const { return star_color_variation; }

void AtmosphereSkyMaterial::set_twinkle_speed(float p_val) {
	twinkle_speed = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "twinkle_speed", twinkle_speed);
}
float AtmosphereSkyMaterial::get_twinkle_speed() const { return twinkle_speed; }

void AtmosphereSkyMaterial::set_star_texture(const Ref<Texture2D> &p_tex) {
	star_texture = p_tex;
	if (p_tex.is_valid()) {
		RS::get_singleton()->material_set_param(_get_material(), "star_texture", p_tex->get_rid());
	} else {
		RS::get_singleton()->material_set_param(_get_material(), "star_texture", Variant());
	}
	_update_shader(use_debanding, star_texture.is_valid(), moon_texture.is_valid());
	if (shader_set) {
		RS::get_singleton()->material_set_shader(_get_material(), get_shader_cache());
	}
}
Ref<Texture2D> AtmosphereSkyMaterial::get_star_texture() const { return star_texture; }

void AtmosphereSkyMaterial::set_moon_disk_scale(float p_val) {
	moon_disk_scale = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "moon_disk_scale", moon_disk_scale);
}
float AtmosphereSkyMaterial::get_moon_disk_scale() const { return moon_disk_scale; }

void AtmosphereSkyMaterial::set_moon_luminance_intensity(float p_val) {
	moon_luminance_intensity = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "moon_luminance_intensity", moon_luminance_intensity);
}
float AtmosphereSkyMaterial::get_moon_luminance_intensity() const { return moon_luminance_intensity; }

void AtmosphereSkyMaterial::set_moon_glow_intensity(float p_val) {
	moon_glow_intensity = p_val;
	RS::get_singleton()->material_set_param(_get_material(), "moon_glow_intensity", moon_glow_intensity);
}
float AtmosphereSkyMaterial::get_moon_glow_intensity() const { return moon_glow_intensity; }

void AtmosphereSkyMaterial::set_moon_glow_color(Color p_color) {
	moon_glow_color = p_color;
	RS::get_singleton()->material_set_param(_get_material(), "moon_glow_color", moon_glow_color);
}
Color AtmosphereSkyMaterial::get_moon_glow_color() const { return moon_glow_color; }

void AtmosphereSkyMaterial::set_moon_texture(const Ref<Texture2D> &p_tex) {
	moon_texture = p_tex;
	if (p_tex.is_valid()) {
		RS::get_singleton()->material_set_param(_get_material(), "moon_texture", p_tex->get_rid());
	} else {
		RS::get_singleton()->material_set_param(_get_material(), "moon_texture", Variant());
	}
	_update_shader(use_debanding, star_texture.is_valid(), moon_texture.is_valid());
	if (shader_set) {
		RS::get_singleton()->material_set_shader(_get_material(), get_shader_cache());
	}
}
Ref<Texture2D> AtmosphereSkyMaterial::get_moon_texture() const { return moon_texture; }

Shader::Mode AtmosphereSkyMaterial::get_shader_mode() const {
	return Shader::MODE_SKY;
}

RID AtmosphereSkyMaterial::get_shader_cache() const {
	return shader_cache[int(use_debanding) | (int(star_texture.is_valid()) << 1) | (int(moon_texture.is_valid()) << 2)];
}

RID AtmosphereSkyMaterial::get_rid() const {
	_update_shader(use_debanding, star_texture.is_valid(), moon_texture.is_valid());
	if (!shader_set) {
		RS::get_singleton()->material_set_shader(_get_material(), get_shader_cache());
		shader_set = true;
	}
	_bind_atmosphere_luts();
	if (!params_synced) {
		_sync_atmosphere_params();
	}
	return _get_material();
}

RID AtmosphereSkyMaterial::get_shader_rid() const {
	_update_shader(use_debanding, star_texture.is_valid(), moon_texture.is_valid());
	return get_shader_cache();
}

void AtmosphereSkyMaterial::cleanup_shader() {
	for (int i = 0; i < 8; i++) {
		if (shader_cache[i].is_valid()) {
			RS::get_singleton()->free_rid(shader_cache[i]);
			shader_cache[i] = RID();
		}
	}
}

void AtmosphereSkyMaterial::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_rayleigh_scale", "scale"), &AtmosphereSkyMaterial::set_rayleigh_scale);
	ClassDB::bind_method(D_METHOD("get_rayleigh_scale"), &AtmosphereSkyMaterial::get_rayleigh_scale);
	ClassDB::bind_method(D_METHOD("set_rayleigh_tint", "tint"), &AtmosphereSkyMaterial::set_rayleigh_tint);
	ClassDB::bind_method(D_METHOD("get_rayleigh_tint"), &AtmosphereSkyMaterial::get_rayleigh_tint);
	ClassDB::bind_method(D_METHOD("set_rayleigh_height_scale_km", "height_km"), &AtmosphereSkyMaterial::set_rayleigh_height_scale_km);
	ClassDB::bind_method(D_METHOD("get_rayleigh_height_scale_km"), &AtmosphereSkyMaterial::get_rayleigh_height_scale_km);

	ClassDB::bind_method(D_METHOD("set_mie_scale", "scale"), &AtmosphereSkyMaterial::set_mie_scale);
	ClassDB::bind_method(D_METHOD("get_mie_scale"), &AtmosphereSkyMaterial::get_mie_scale);
	ClassDB::bind_method(D_METHOD("set_mie_anisotropy", "anisotropy"), &AtmosphereSkyMaterial::set_mie_anisotropy);
	ClassDB::bind_method(D_METHOD("get_mie_anisotropy"), &AtmosphereSkyMaterial::get_mie_anisotropy);
	ClassDB::bind_method(D_METHOD("set_mie_tint", "tint"), &AtmosphereSkyMaterial::set_mie_tint);
	ClassDB::bind_method(D_METHOD("get_mie_tint"), &AtmosphereSkyMaterial::get_mie_tint);
	ClassDB::bind_method(D_METHOD("set_mie_height_scale_km", "height_km"), &AtmosphereSkyMaterial::set_mie_height_scale_km);
	ClassDB::bind_method(D_METHOD("get_mie_height_scale_km"), &AtmosphereSkyMaterial::get_mie_height_scale_km);

	ClassDB::bind_method(D_METHOD("set_ozone_density", "density"), &AtmosphereSkyMaterial::set_ozone_density);
	ClassDB::bind_method(D_METHOD("get_ozone_density"), &AtmosphereSkyMaterial::get_ozone_density);
	ClassDB::bind_method(D_METHOD("set_multi_scatter_factor", "factor"), &AtmosphereSkyMaterial::set_multi_scatter_factor);
	ClassDB::bind_method(D_METHOD("get_multi_scatter_factor"), &AtmosphereSkyMaterial::get_multi_scatter_factor);
	ClassDB::bind_method(D_METHOD("set_ground_albedo", "albedo"), &AtmosphereSkyMaterial::set_ground_albedo);
	ClassDB::bind_method(D_METHOD("get_ground_albedo"), &AtmosphereSkyMaterial::get_ground_albedo);
	ClassDB::bind_method(D_METHOD("set_min_lut_altitude", "altitude_m"), &AtmosphereSkyMaterial::set_min_lut_altitude);
	ClassDB::bind_method(D_METHOD("get_min_lut_altitude"), &AtmosphereSkyMaterial::get_min_lut_altitude);
	ClassDB::bind_method(D_METHOD("set_altitude_scale", "scale"), &AtmosphereSkyMaterial::set_altitude_scale);
	ClassDB::bind_method(D_METHOD("get_altitude_scale"), &AtmosphereSkyMaterial::get_altitude_scale);

	ClassDB::bind_method(D_METHOD("set_twilight_exposure_boost", "boost"), &AtmosphereSkyMaterial::set_twilight_exposure_boost);
	ClassDB::bind_method(D_METHOD("get_twilight_exposure_boost"), &AtmosphereSkyMaterial::get_twilight_exposure_boost);
	ClassDB::bind_method(D_METHOD("set_twilight_tint", "tint"), &AtmosphereSkyMaterial::set_twilight_tint);
	ClassDB::bind_method(D_METHOD("get_twilight_tint"), &AtmosphereSkyMaterial::get_twilight_tint);

	ClassDB::bind_method(D_METHOD("set_overcast_amount", "amount"), &AtmosphereSkyMaterial::set_overcast_amount);
	ClassDB::bind_method(D_METHOD("get_overcast_amount"), &AtmosphereSkyMaterial::get_overcast_amount);
	ClassDB::bind_method(D_METHOD("set_overcast_min_brightness", "brightness"), &AtmosphereSkyMaterial::set_overcast_min_brightness);
	ClassDB::bind_method(D_METHOD("get_overcast_min_brightness"), &AtmosphereSkyMaterial::get_overcast_min_brightness);

	ClassDB::bind_method(D_METHOD("set_sun_disk_scale", "scale"), &AtmosphereSkyMaterial::set_sun_disk_scale);
	ClassDB::bind_method(D_METHOD("get_sun_disk_scale"), &AtmosphereSkyMaterial::get_sun_disk_scale);
	ClassDB::bind_method(D_METHOD("set_sun_glow_intensity", "intensity"), &AtmosphereSkyMaterial::set_sun_glow_intensity);
	ClassDB::bind_method(D_METHOD("get_sun_glow_intensity"), &AtmosphereSkyMaterial::get_sun_glow_intensity);
	ClassDB::bind_method(D_METHOD("set_energy_multiplier", "multiplier"), &AtmosphereSkyMaterial::set_energy_multiplier);
	ClassDB::bind_method(D_METHOD("get_energy_multiplier"), &AtmosphereSkyMaterial::get_energy_multiplier);
	ClassDB::bind_method(D_METHOD("set_use_debanding", "enabled"), &AtmosphereSkyMaterial::set_use_debanding);
	ClassDB::bind_method(D_METHOD("get_use_debanding"), &AtmosphereSkyMaterial::get_use_debanding);

	ClassDB::bind_method(D_METHOD("set_night_zenith_color", "color"), &AtmosphereSkyMaterial::set_night_zenith_color);
	ClassDB::bind_method(D_METHOD("get_night_zenith_color"), &AtmosphereSkyMaterial::get_night_zenith_color);
	ClassDB::bind_method(D_METHOD("set_night_horizon_color", "color"), &AtmosphereSkyMaterial::set_night_horizon_color);
	ClassDB::bind_method(D_METHOD("get_night_horizon_color"), &AtmosphereSkyMaterial::get_night_horizon_color);
	ClassDB::bind_method(D_METHOD("set_night_energy", "energy"), &AtmosphereSkyMaterial::set_night_energy);
	ClassDB::bind_method(D_METHOD("get_night_energy"), &AtmosphereSkyMaterial::get_night_energy);

	ClassDB::bind_method(D_METHOD("set_star_density", "density"), &AtmosphereSkyMaterial::set_star_density);
	ClassDB::bind_method(D_METHOD("get_star_density"), &AtmosphereSkyMaterial::get_star_density);
	ClassDB::bind_method(D_METHOD("set_star_brightness", "brightness"), &AtmosphereSkyMaterial::set_star_brightness);
	ClassDB::bind_method(D_METHOD("get_star_brightness"), &AtmosphereSkyMaterial::get_star_brightness);
	ClassDB::bind_method(D_METHOD("set_star_color_variation", "variation"), &AtmosphereSkyMaterial::set_star_color_variation);
	ClassDB::bind_method(D_METHOD("get_star_color_variation"), &AtmosphereSkyMaterial::get_star_color_variation);
	ClassDB::bind_method(D_METHOD("set_twinkle_speed", "speed"), &AtmosphereSkyMaterial::set_twinkle_speed);
	ClassDB::bind_method(D_METHOD("get_twinkle_speed"), &AtmosphereSkyMaterial::get_twinkle_speed);
	ClassDB::bind_method(D_METHOD("set_star_texture", "texture"), &AtmosphereSkyMaterial::set_star_texture);
	ClassDB::bind_method(D_METHOD("get_star_texture"), &AtmosphereSkyMaterial::get_star_texture);

	ClassDB::bind_method(D_METHOD("set_moon_disk_scale", "scale"), &AtmosphereSkyMaterial::set_moon_disk_scale);
	ClassDB::bind_method(D_METHOD("get_moon_disk_scale"), &AtmosphereSkyMaterial::get_moon_disk_scale);
	ClassDB::bind_method(D_METHOD("set_moon_luminance_intensity", "intensity"), &AtmosphereSkyMaterial::set_moon_luminance_intensity);
	ClassDB::bind_method(D_METHOD("get_moon_luminance_intensity"), &AtmosphereSkyMaterial::get_moon_luminance_intensity);
	ClassDB::bind_method(D_METHOD("set_moon_glow_intensity", "intensity"), &AtmosphereSkyMaterial::set_moon_glow_intensity);
	ClassDB::bind_method(D_METHOD("get_moon_glow_intensity"), &AtmosphereSkyMaterial::get_moon_glow_intensity);
	ClassDB::bind_method(D_METHOD("set_moon_glow_color", "color"), &AtmosphereSkyMaterial::set_moon_glow_color);
	ClassDB::bind_method(D_METHOD("get_moon_glow_color"), &AtmosphereSkyMaterial::get_moon_glow_color);
	ClassDB::bind_method(D_METHOD("set_moon_texture", "texture"), &AtmosphereSkyMaterial::set_moon_texture);
	ClassDB::bind_method(D_METHOD("get_moon_texture"), &AtmosphereSkyMaterial::get_moon_texture);

	ADD_GROUP("Atmosphere", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rayleigh_scale", PROPERTY_HINT_RANGE, "0,8,0.01,or_greater"), "set_rayleigh_scale", "get_rayleigh_scale");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "rayleigh_tint", PROPERTY_HINT_COLOR_NO_ALPHA), "set_rayleigh_tint", "get_rayleigh_tint");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "rayleigh_height_scale_km", PROPERTY_HINT_RANGE, "0.5,30,0.1"), "set_rayleigh_height_scale_km", "get_rayleigh_height_scale_km");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "mie_scale", PROPERTY_HINT_RANGE, "0,16,0.01,or_greater"), "set_mie_scale", "get_mie_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "mie_anisotropy", PROPERTY_HINT_RANGE, "-0.99,0.99,0.01"), "set_mie_anisotropy", "get_mie_anisotropy");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "mie_tint", PROPERTY_HINT_COLOR_NO_ALPHA), "set_mie_tint", "get_mie_tint");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "mie_height_scale_km", PROPERTY_HINT_RANGE, "0.1,10,0.05"), "set_mie_height_scale_km", "get_mie_height_scale_km");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "ozone_density", PROPERTY_HINT_RANGE, "0,6,0.05,or_greater"), "set_ozone_density", "get_ozone_density");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "multi_scatter_factor", PROPERTY_HINT_RANGE, "0,4,0.05,or_greater"), "set_multi_scatter_factor", "get_multi_scatter_factor");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "ground_albedo", PROPERTY_HINT_COLOR_NO_ALPHA), "set_ground_albedo", "get_ground_albedo");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "min_lut_altitude", PROPERTY_HINT_RANGE, "1,5000,1,or_greater,suffix:m"), "set_min_lut_altitude", "get_min_lut_altitude");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "altitude_scale", PROPERTY_HINT_RANGE, "0.01,1000,0.01"), "set_altitude_scale", "get_altitude_scale");

	ADD_GROUP("Twilight / Blue Hour", "twilight_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "twilight_exposure_boost", PROPERTY_HINT_RANGE, "0,5,0.05,or_greater"), "set_twilight_exposure_boost", "get_twilight_exposure_boost");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "twilight_tint", PROPERTY_HINT_COLOR_NO_ALPHA), "set_twilight_tint", "get_twilight_tint");

	ADD_GROUP("Overcast", "overcast_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "overcast_amount", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_overcast_amount", "get_overcast_amount");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "overcast_min_brightness", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_overcast_min_brightness", "get_overcast_min_brightness");

	ADD_GROUP("Sun", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sun_disk_scale", PROPERTY_HINT_RANGE, "0,10,0.05,or_greater"), "set_sun_disk_scale", "get_sun_disk_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sun_glow_intensity", PROPERTY_HINT_RANGE, "0,16,0.05,or_greater"), "set_sun_glow_intensity", "get_sun_glow_intensity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "energy_multiplier", PROPERTY_HINT_RANGE, "0,32,0.01,or_greater"), "set_energy_multiplier", "get_energy_multiplier");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "use_debanding"), "set_use_debanding", "get_use_debanding");

	ADD_GROUP("Night Sky", "night_");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "night_zenith_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_night_zenith_color", "get_night_zenith_color");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "night_horizon_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_night_horizon_color", "get_night_horizon_color");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "night_energy", PROPERTY_HINT_RANGE, "0,8,0.05,or_greater"), "set_night_energy", "get_night_energy");

	ADD_GROUP("Stars", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "star_density", PROPERTY_HINT_RANGE, "0.2,3,0.05"), "set_star_density", "get_star_density");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "star_brightness", PROPERTY_HINT_RANGE, "0,4,0.05,or_greater"), "set_star_brightness", "get_star_brightness");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "star_color_variation", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_star_color_variation", "get_star_color_variation");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "twinkle_speed", PROPERTY_HINT_RANGE, "0,10,0.05"), "set_twinkle_speed", "get_twinkle_speed");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "star_texture", PROPERTY_HINT_RESOURCE_TYPE, Texture2D::get_class_static()), "set_star_texture", "get_star_texture");

	ADD_GROUP("Moon", "moon_");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "moon_disk_scale", PROPERTY_HINT_RANGE, "0,10,0.05,or_greater"), "set_moon_disk_scale", "get_moon_disk_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "moon_luminance_intensity", PROPERTY_HINT_RANGE, "0,16,0.05,or_greater"), "set_moon_luminance_intensity", "get_moon_luminance_intensity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "moon_glow_intensity", PROPERTY_HINT_RANGE, "0,4,0.05,or_greater"), "set_moon_glow_intensity", "get_moon_glow_intensity");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "moon_glow_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_moon_glow_color", "get_moon_glow_color");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "moon_texture", PROPERTY_HINT_RESOURCE_TYPE, Texture2D::get_class_static()), "set_moon_texture", "get_moon_texture");
}

void AtmosphereSkyMaterial::_update_shader(bool p_use_debanding, bool p_use_star_texture, bool p_use_moon_texture) {
	MutexLock shader_lock(shader_mutex);
	int index = int(p_use_debanding) | (int(p_use_star_texture) << 1) | (int(p_use_moon_texture) << 2);
	if (shader_cache[index].is_null()) {
		shader_cache[index] = RS::get_singleton()->shader_create();

		String star_code;
		if (p_use_star_texture) {
			star_code = R"(
	vec3 star_col = texture(star_texture, SKY_COORDS).rgb * star_brightness;
)";
		} else {
			star_code = R"(
	vec3 star_col = procedural_stars(dir, star_density, star_color_variation, TIME * twinkle_speed) * star_brightness;
)";
		}

		String moon_surface_code;
		if (p_use_moon_texture) {
			moon_surface_code = R"(
		vec2 moon_uv = vec2(u, v) * 0.5 + 0.5;
		vec3 moon_tex = texture(moon_texture, moon_uv).rgb;
		return moon_tex * phase_lit * limb * moon_luminance_intensity;
)";
		} else {
			moon_surface_code = R"(
		return vec3(0.92, 0.94, 0.98) * phase_lit * limb * moon_luminance_intensity;
)";
		}

		String code = vformat(R"(
// NOTE: Shader automatically generated by AtmosphereSkyMaterial (Hillaire 2020 3-LUT physical atmosphere).

shader_type sky;
%s

uniform sampler2D atmosphere_sky_lut : filter_linear, repeat_disable, hint_default_black;
uniform sampler2D atmosphere_transmittance_lut : filter_linear, repeat_disable, hint_default_white;

uniform vec4 ground_albedo : source_color = vec4(0.3, 0.3, 0.3, 1.0);
uniform float min_lut_altitude = 200.0;
uniform float altitude_scale = 1.0;
uniform float overcast_amount = 0.0;
uniform float sun_disk_scale = 1.0;
uniform float sun_glow_intensity = 2.0;
uniform float energy_multiplier = 1.0;

uniform vec4 night_zenith_color : source_color = vec4(0.012, 0.018, 0.042, 1.0);
uniform vec4 night_horizon_color : source_color = vec4(0.030, 0.045, 0.085, 1.0);
uniform float night_energy = 1.0;

uniform float star_density = 1.0;
uniform float star_brightness = 0.6;
uniform float star_color_variation = 0.4;
uniform float twinkle_speed = 1.5;
uniform sampler2D star_texture : filter_linear, repeat_enable, source_color, hint_default_black;

uniform float moon_disk_scale = 1.0;
uniform float moon_luminance_intensity = 1.5;
uniform float moon_glow_intensity = 0.35;
uniform vec4 moon_glow_color : source_color = vec4(0.55, 0.68, 0.92, 1.0);
uniform sampler2D moon_texture : filter_linear, repeat_disable, source_color, hint_default_white;

const float EARTH_R = 6371.0;
const float ATMOS_THICK = 100.0;

vec3 sample_sky_lut(vec3 dir) {
	float phi = atan(dir.z, dir.x);
	float theta = asin(clamp(dir.y, -1.0, 1.0));
	vec2 uv;
	uv.x = phi / (2.0 * PI) + 0.5;
	uv.y = sqrt(abs(theta) / (PI * 0.5)) * sign(theta) * 0.5 + 0.5;
	return texture(atmosphere_sky_lut, uv).rgb;
}

vec3 sample_transmittance(float mu, float eye_alt_km) {
	float r = EARTH_R + clamp(eye_alt_km, 0.001, ATMOS_THICK - 0.1);
	float r_top = EARTH_R + ATMOS_THICK;
	float H = sqrt(max(0.0, r_top * r_top - EARTH_R * EARTH_R));
	float rho = sqrt(max(0.0, r * r - EARTH_R * EARTH_R));
	float disc = r * r * (mu * mu - 1.0) + r_top * r_top;
	float d = max(0.0, -r * mu + sqrt(max(0.0, disc)));
	float d_min = r_top - r;
	float d_max = rho + H;
	vec2 uv = clamp(vec2((d - d_min) / max(d_max - d_min, 1e-5), rho / max(H, 1e-5)), vec2(0.0), vec2(1.0));
	return texture(atmosphere_transmittance_lut, uv).rgb;
}

vec3 hash33(vec3 p) {
	p = fract(p * vec3(0.1031, 0.1030, 0.0973));
	p += dot(p, p.yxz + 33.33);
	return fract((p.xxy + p.yxx) * p.zyx);
}

vec3 star_layer(vec3 dir, float scale, float threshold, float color_var, float t) {
	vec3 p = dir * scale;
	vec3 cell = floor(p);
	vec3 f = fract(p) - 0.5;
	vec3 rnd = hash33(cell);
	if (rnd.x < threshold) {
		return vec3(0.0);
	}
	vec3 jitter = (rnd - 0.5) * 0.6;
	float dist = length(f - jitter);
	float size = mix(0.04, 0.11, rnd.y);
	float core = smoothstep(size, 0.0, dist);
	core = core * core;
	float twinkle = 0.72 + 0.28 * sin(t * (1.2 + rnd.z * 3.5) + rnd.x * 62.83);
	vec3 tint = mix(vec3(0.75, 0.85, 1.0), vec3(1.0, 0.88, 0.72), rnd.z);
	vec3 col = mix(vec3(1.0), tint, color_var);
	return col * core * twinkle * mix(0.35, 1.8, rnd.y * rnd.y);
}

vec3 procedural_stars(vec3 dir, float density, float color_var, float t) {
	float s1 = 160.0 * clamp(density, 0.2, 3.0);
	float s2 = 340.0 * clamp(density, 0.2, 3.0);
	vec3 c = star_layer(dir, s1, 0.90, color_var, t);
	c += star_layer(dir, s2, 0.84, color_var, t * 1.3) * 0.55;
	return c;
}

vec3 render_moon(vec3 dir, vec3 moon_dir, vec3 sun_dir) {
	float moon_angle = max(moon_disk_scale, 0.01) * 0.53 * PI / 180.0;
	float min_cos = cos(moon_angle);
	float cos_th = dot(dir, moon_dir);

	if (cos_th >= min_cos && dir.y > -0.02) {
		vec3 ref_up = abs(moon_dir.y) > 0.99 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
		vec3 m_right = normalize(cross(ref_up, moon_dir));
		vec3 m_up = normalize(cross(moon_dir, m_right));
		float sin_ang = max(sqrt(1.0 - min_cos * min_cos), 1e-5);
		vec3 d = dir - moon_dir * cos_th;
		float u = dot(d, m_right) / sin_ang;
		float v = dot(d, m_up) / sin_ang;
		float r2 = u * u + v * v;
		float z = sqrt(max(0.0, 1.0 - r2));
		// Smooth anti-aliased edge + subtle limb darkening.
		float edge = smoothstep(1.0, 0.92, sqrt(r2));
		float limb = mix(0.75, 1.0, pow(z, 0.4)) * edge;
		// Spherical lunar phase from sun direction.
		vec3 m_normal = normalize(m_right * u + m_up * v - moon_dir * z);
		float phase_lit = mix(0.06, 1.0, smoothstep(-0.08, 0.25, dot(m_normal, sun_dir)));
%s
	}

	// Soft moonlight atmospheric halo.
	float offset = max(min_cos - cos_th, 0.0);
	float halo = (exp(-offset * 40000.0) * 0.35 + 0.004 / (0.02 + offset * 240.0)) * moon_glow_intensity;
	return moon_glow_color.rgb * halo * smoothstep(-0.05, 0.08, moon_dir.y);
}

void sky() {
	vec3 dir = normalize(EYEDIR);
	vec3 sun_dir = LIGHT0_ENABLED ? normalize(LIGHT0_DIRECTION) : vec3(0.0, 0.5, 0.866);
	vec3 sun_col = LIGHT0_ENABLED ? LIGHT0_COLOR : vec3(1.0);
	float sun_energy = LIGHT0_ENABLED ? LIGHT0_ENERGY : 1.0;

	// 1. Physical atmosphere from precomputed Hillaire 3-LUT Sky-View texture.
	vec3 col = sample_sky_lut(dir);

	// 2. Solar disk + Mie bloom halo (attenuated by transmittance LUT & overcast).
	float day_clear = 1.0 - clamp(overcast_amount, 0.0, 1.0);
	if (LIGHT0_ENABLED && sun_disk_scale > 0.001 && dir.y > -0.02 && sun_dir.y > -0.05) {
		float sun_angle = max(sun_disk_scale, 0.01) * 0.53 * PI / 180.0;
		float min_sun_cos = cos(sun_angle);
		float cos_th = dot(dir, sun_dir);
		float eye_alt_km = max(min_lut_altitude, POSITION.y * altitude_scale) * 0.001;
		vec3 trans = sample_transmittance(max(sun_dir.y, -0.02), eye_alt_km);
		float horizon_mask = smoothstep(-0.01, 0.015, dir.y) * smoothstep(-0.04, 0.02, sun_dir.y);
		if (cos_th >= min_sun_cos) {
			col += sun_col * trans * sun_energy * 25.0 * horizon_mask * day_clear;
		} else if (sun_glow_intensity > 0.001) {
			float offset = min_sun_cos - cos_th;
			float glow = exp(-offset * 45000.0) * 0.5 + 0.008 / (0.015 + offset * 280.0);
			col += sun_col * trans * glow * sun_glow_intensity * horizon_mask * day_clear;
		}
	}

	// 3. Night sky airglow gradient + stars + moon (fades in smoothly after Blue Hour).
	float night_blend = smoothstep(-0.04, -0.22, sun_dir.y);
	if (night_blend > 0.001) {
		float horizon_t = pow(1.0 - clamp(dir.y, 0.0, 1.0), 3.0);
		vec3 night_bg = mix(night_zenith_color.rgb, night_horizon_color.rgb, horizon_t) * night_energy;
		col += night_bg * night_blend;

		float upper_mask = smoothstep(0.0, 0.12, dir.y) * day_clear;
		if (upper_mask > 0.001 && star_brightness > 0.001) {
%s
			col += star_col * upper_mask * night_blend;
		}

		vec3 moon_dir = LIGHT1_ENABLED ? normalize(LIGHT1_DIRECTION) : normalize(-sun_dir);
		if (moon_dir.y > -0.05 && (moon_luminance_intensity > 0.001 || moon_glow_intensity > 0.001)) {
			col += render_moon(dir, moon_dir, sun_dir) * night_blend * day_clear;
		}
	}

	// 4. Ground hemisphere subtle tint below horizon.
	if (dir.y < 0.0) {
		float ground_fade = smoothstep(0.0, -0.15, dir.y);
		vec3 horizon_col = sample_sky_lut(normalize(vec3(dir.x, 0.01, dir.z)));
		vec3 ground_lit = ground_albedo.rgb * (horizon_col * 0.6 + night_horizon_color.rgb * night_energy * night_blend);
		col = mix(col, ground_lit, ground_fade);
	}

	COLOR = col * energy_multiplier;
}
)",
				p_use_debanding ? "render_mode use_debanding;" : "",
				moon_surface_code,
				star_code);

		RS::get_singleton()->shader_set_code(shader_cache[index], code);
	}
}

AtmosphereSkyMaterial::AtmosphereSkyMaterial() {
	_set_material(RS::get_singleton()->material_create());
	set_ground_albedo(ground_albedo);
	set_min_lut_altitude(min_lut_altitude);
	set_altitude_scale(altitude_scale);
	set_overcast_amount(overcast_amount);
	set_sun_disk_scale(sun_disk_scale);
	set_sun_glow_intensity(sun_glow_intensity);
	set_energy_multiplier(energy_multiplier);
	set_night_zenith_color(night_zenith_color);
	set_night_horizon_color(night_horizon_color);
	set_night_energy(night_energy);
	set_star_density(star_density);
	set_star_brightness(star_brightness);
	set_star_color_variation(star_color_variation);
	set_twinkle_speed(twinkle_speed);
	set_moon_disk_scale(moon_disk_scale);
	set_moon_luminance_intensity(moon_luminance_intensity);
	set_moon_glow_intensity(moon_glow_intensity);
	set_moon_glow_color(moon_glow_color);
	set_use_debanding(true);
	_bind_atmosphere_luts();
	_sync_atmosphere_params();
}

AtmosphereSkyMaterial::~AtmosphereSkyMaterial() {
}
