/**************************************************************************/
/*  volumetric_cloud.cpp                                                  */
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

#include "volumetric_cloud.h"

#include "core/object/callable_mp.h"
#include "core/object/class_db.h"
#include "servers/rendering/rendering_server.h"

void VolumetricCloud::_sync_params() {
	if (!cloud_rid.is_valid() || !RS::get_singleton()) {
		return;
	}
	RS::get_singleton()->volumetric_cloud_set_parameters(cloud_rid, params);
}

void VolumetricCloud::_on_texture_changed() {
	params.weather_map = weather_map.is_valid() ? weather_map->get_rid() : RID();
	params.height_profile_1 = height_profile_1.is_valid() ? height_profile_1->get_rid() : RID();
	params.height_profile_2 = height_profile_2.is_valid() ? height_profile_2->get_rid() : RID();
	params.shape_noise = shape_noise.is_valid() ? shape_noise->get_rid() : RID();
	params.detail_noise = detail_noise.is_valid() ? detail_noise->get_rid() : RID();
	_sync_params();
}

template <typename T>
void VolumetricCloud::_set_texture(Ref<T> &r_slot, RID &r_rid, const Ref<T> &p_tex) {
	if (r_slot == p_tex) {
		return;
	}
	if (r_slot.is_valid()) {
		r_slot->disconnect_changed(callable_mp(this, &VolumetricCloud::_on_texture_changed));
	}
	r_slot = p_tex;
	if (r_slot.is_valid()) {
		r_slot->connect_changed(callable_mp(this, &VolumetricCloud::_on_texture_changed));
	}
	r_rid = r_slot.is_valid() ? r_slot->get_rid() : RID();
	_sync_params();
}

#define VC_PROP(m_type, m_setter, m_getter, m_field, m_expr) \
	void VolumetricCloud::m_setter(m_type p_val) { \
		m_type v = (m_expr); \
		if (params.m_field == v) { \
			return; \
		} \
		params.m_field = v; \
		_sync_params(); \
	} \
	m_type VolumetricCloud::m_getter() const { return params.m_field; }

VC_PROP(bool, set_enabled, is_enabled, enabled, p_val)

void VolumetricCloud::set_render_mode(RenderMode p_mode) {
	int m = int(p_mode);
	if (params.render_mode == m) {
		return;
	}
	params.render_mode = m;
	_sync_params();
	notify_property_list_changed();
}
VolumetricCloud::RenderMode VolumetricCloud::get_render_mode() const { return RenderMode(params.render_mode); }

VC_PROP(float, set_coverage, get_coverage, coverage, p_val)
VC_PROP(float, set_density, get_density, density, p_val)
VC_PROP(float, set_sharpness, get_sharpness, sharpness, CLAMP(p_val, 0.0f, 1.0f))
VC_PROP(float, set_cloud_floor, get_cloud_floor, cloud_floor, p_val)
VC_PROP(float, set_cloud_ceiling, get_cloud_ceiling, cloud_ceiling, p_val)
VC_PROP(float, set_cloud_scale, get_cloud_scale, cloud_scale, MAX(p_val, 0.005f))
VC_PROP(float, set_weather_noise_scale, get_weather_noise_scale, weather_noise_scale, MAX(p_val, 500.0f))
VC_PROP(float, set_shape_noise_scale, get_shape_noise_scale, shape_noise_scale, MAX(p_val, 100.0f))
VC_PROP(float, set_detail_noise_scale, get_detail_noise_scale, detail_noise_scale, MAX(p_val, 25.0f))
VC_PROP(float, set_vertical_noise_detail, get_vertical_noise_detail, vertical_noise_detail, MAX(p_val, 0.05f))
VC_PROP(float, set_detail_erosion, get_detail_erosion, detail_erosion, p_val)
VC_PROP(float, set_detail_inversion_height, get_detail_inversion_height, detail_inversion_height, p_val)
VC_PROP(float, set_coverage_density_influence, get_coverage_density_influence, coverage_density_influence, p_val)
VC_PROP(float, set_curl_strength, get_curl_strength, curl_strength, p_val)
VC_PROP(float, set_cloud_type_influence, get_cloud_type_influence, cloud_type_influence, p_val)
VC_PROP(float, set_cloud_type_scale, get_cloud_type_scale, cloud_type_scale, MAX(p_val, 0.02f))
VC_PROP(float, set_cloud_type_bias, get_cloud_type_bias, cloud_type_bias, p_val)
VC_PROP(float, set_cloud_type_contrast, get_cloud_type_contrast, cloud_type_contrast, MAX(p_val, 0.1f))
VC_PROP(bool, set_weather_map_as_mask, is_weather_map_as_mask, weather_map_as_mask, p_val)
VC_PROP(float, set_weather_map_world_size, get_weather_map_world_size, weather_map_world_size, MAX(p_val, 100.0f))
VC_PROP(float, set_light_absorption, get_light_absorption, light_absorption, p_val)
VC_PROP(float, set_powder_strength, get_powder_strength, powder_strength, p_val)
VC_PROP(float, set_anisotropy, get_anisotropy, anisotropy, p_val)
VC_PROP(float, set_back_anisotropy, get_back_anisotropy, back_anisotropy, p_val)
VC_PROP(int, set_multi_scatter_octaves, get_multi_scatter_octaves, multi_scatter_octaves, CLAMP(p_val, 1, 4))
VC_PROP(float, set_ambient_occlusion_strength, get_ambient_occlusion_strength, ambient_occlusion_strength, CLAMP(p_val, 0.0f, 1.0f))
VC_PROP(float, set_silver_lining_intensity, get_silver_lining_intensity, silver_lining_intensity, CLAMP(p_val, 0.0f, 2.0f))
VC_PROP(Color, set_ambient_color, get_ambient_color, ambient_color, p_val)
VC_PROP(float, set_ambient_sky_affect, get_ambient_sky_affect, ambient_sky_affect, p_val)
VC_PROP(float, set_aerial_perspective_distance, get_aerial_perspective_distance, aerial_perspective_distance, MAX(p_val, 100.0f))

void VolumetricCloud::set_sky_ibl_enabled(bool p_enabled) {
	if (params.sky_ibl_enabled == p_enabled) {
		return;
	}
	params.sky_ibl_enabled = p_enabled;
	_sync_params();
	notify_property_list_changed();
}
bool VolumetricCloud::is_sky_ibl_enabled() const { return params.sky_ibl_enabled; }

VC_PROP(float, set_sky_reflection_affect, get_sky_reflection_affect, sky_reflection_affect, CLAMP(p_val, 0.0f, 1.0f))
VC_PROP(float, set_sky_ambient_affect, get_sky_ambient_affect, sky_ambient_affect, CLAMP(p_val, 0.0f, 1.0f))
VC_PROP(Vector2, set_wind_direction, get_wind_direction, wind_direction, p_val)
VC_PROP(float, set_wind_speed, get_wind_speed, wind_speed, p_val)
VC_PROP(float, set_detail_wind_speed, get_detail_wind_speed, detail_wind_speed, p_val)
VC_PROP(bool, set_cast_shadows, is_casting_shadows, cast_shadows, p_val)
VC_PROP(int, set_shadow_map_size, get_shadow_map_size, shadow_map_size, CLAMP(p_val, 128, 2048))
VC_PROP(float, set_shadow_coverage_radius, get_shadow_coverage_radius, shadow_coverage_radius, MAX(p_val, 50.0f))
VC_PROP(float, set_shadow_strength, get_shadow_strength, shadow_strength, CLAMP(p_val, 0.0f, 1.0f))
VC_PROP(bool, set_shadow_pcf_filter, get_shadow_pcf_filter, shadow_pcf_filter, p_val)
VC_PROP(bool, set_god_rays_enabled, is_god_rays_enabled, god_rays_enabled, p_val)
VC_PROP(float, set_god_rays_intensity, get_god_rays_intensity, god_rays_intensity, MAX(p_val, 0.0f))
VC_PROP(float, set_god_rays_density, get_god_rays_density, god_rays_density, CLAMP(p_val, 0.0f, 4.0f))
VC_PROP(float, set_god_rays_max_distance, get_god_rays_max_distance, god_rays_max_distance, MAX(p_val, 500.0f))
VC_PROP(float, set_god_rays_threshold, get_god_rays_threshold, god_rays_threshold, CLAMP(p_val, 0.0f, 0.85f))
VC_PROP(float, set_god_rays_shadow_darkening, get_god_rays_shadow_darkening, god_rays_shadow_darkening, CLAMP(p_val, 0.0f, 1.0f))

void VolumetricCloud::set_resolution_scale(ResolutionScale p_scale) {
	int s = int(p_scale);
	if (params.resolution_scale == s) {
		return;
	}
	params.resolution_scale = s;
	_sync_params();
}
VolumetricCloud::ResolutionScale VolumetricCloud::get_resolution_scale() const { return ResolutionScale(params.resolution_scale); }

VC_PROP(bool, set_checkerboard_rendering, is_checkerboard_rendering, checkerboard_rendering, p_val)
VC_PROP(int, set_max_steps, get_max_steps, max_steps, CLAMP(p_val, 16, 256))
VC_PROP(int, set_light_steps, get_light_steps, light_steps, CLAMP(p_val, 2, 16))
VC_PROP(float, set_temporal_blend, get_temporal_blend, temporal_blend, CLAMP(p_val, 0.0f, 0.98f))
VC_PROP(float, set_spatial_denoise_strength, get_spatial_denoise_strength, spatial_denoise_strength, CLAMP(p_val, 0.0f, 1.0f))
VC_PROP(int, set_sky_baked_resolution, get_sky_baked_resolution, sky_baked_resolution, CLAMP(p_val, 256, 2048))
VC_PROP(int, set_sky_baked_update_frames, get_sky_baked_update_frames, sky_baked_update_frames, CLAMP(p_val, 1, 64))

#undef VC_PROP

void VolumetricCloud::set_weather_map(const Ref<Texture2D> &p_tex) {
	bool had = weather_map.is_valid();
	_set_texture(weather_map, params.weather_map, p_tex);
	if (had != weather_map.is_valid()) {
		notify_property_list_changed();
	}
}
Ref<Texture2D> VolumetricCloud::get_weather_map() const { return weather_map; }

void VolumetricCloud::set_height_profile_1(const Ref<Texture2D> &p_tex) { _set_texture(height_profile_1, params.height_profile_1, p_tex); }
Ref<Texture2D> VolumetricCloud::get_height_profile_1() const { return height_profile_1; }

void VolumetricCloud::set_height_profile_2(const Ref<Texture2D> &p_tex) { _set_texture(height_profile_2, params.height_profile_2, p_tex); }
Ref<Texture2D> VolumetricCloud::get_height_profile_2() const { return height_profile_2; }

void VolumetricCloud::set_shape_noise(const Ref<Texture3D> &p_tex) { _set_texture(shape_noise, params.shape_noise, p_tex); }
Ref<Texture3D> VolumetricCloud::get_shape_noise() const { return shape_noise; }

void VolumetricCloud::set_detail_noise(const Ref<Texture3D> &p_tex) { _set_texture(detail_noise, params.detail_noise, p_tex); }
Ref<Texture3D> VolumetricCloud::get_detail_noise() const { return detail_noise; }

void VolumetricCloud::_validate_property(PropertyInfo &p_property) const {
	if (params.render_mode == RENDER_MODE_VOLUMETRIC) {
		if (p_property.name == "sky_baked_resolution" || p_property.name == "sky_baked_update_frames") {
			p_property.usage = PROPERTY_USAGE_NO_EDITOR;
		}
	} else {
		if (p_property.name == "resolution_scale" || p_property.name == "checkerboard_rendering" ||
				p_property.name == "temporal_blend" || p_property.name == "spatial_denoise_strength") {
			p_property.usage = PROPERTY_USAGE_NO_EDITOR;
		}
	}
	if (!params.sky_ibl_enabled && (p_property.name == "sky_reflection_affect" || p_property.name == "sky_ambient_affect")) {
		p_property.usage = PROPERTY_USAGE_NO_EDITOR;
	}
	if (weather_map.is_null() && (p_property.name == "weather_map_as_mask" || p_property.name == "weather_map_world_size")) {
		p_property.usage = PROPERTY_USAGE_NO_EDITOR;
	}
}

void VolumetricCloud::_bind_methods() {
	ClassDB::bind_method(D_METHOD("set_enabled", "enabled"), &VolumetricCloud::set_enabled);
	ClassDB::bind_method(D_METHOD("is_enabled"), &VolumetricCloud::is_enabled);
	ClassDB::bind_method(D_METHOD("set_render_mode", "mode"), &VolumetricCloud::set_render_mode);
	ClassDB::bind_method(D_METHOD("get_render_mode"), &VolumetricCloud::get_render_mode);

	ClassDB::bind_method(D_METHOD("set_coverage", "coverage"), &VolumetricCloud::set_coverage);
	ClassDB::bind_method(D_METHOD("get_coverage"), &VolumetricCloud::get_coverage);
	ClassDB::bind_method(D_METHOD("set_density", "density"), &VolumetricCloud::set_density);
	ClassDB::bind_method(D_METHOD("get_density"), &VolumetricCloud::get_density);
	ClassDB::bind_method(D_METHOD("set_sharpness", "sharpness"), &VolumetricCloud::set_sharpness);
	ClassDB::bind_method(D_METHOD("get_sharpness"), &VolumetricCloud::get_sharpness);
	ClassDB::bind_method(D_METHOD("set_cloud_floor", "floor_m"), &VolumetricCloud::set_cloud_floor);
	ClassDB::bind_method(D_METHOD("get_cloud_floor"), &VolumetricCloud::get_cloud_floor);
	ClassDB::bind_method(D_METHOD("set_cloud_ceiling", "ceiling_m"), &VolumetricCloud::set_cloud_ceiling);
	ClassDB::bind_method(D_METHOD("get_cloud_ceiling"), &VolumetricCloud::get_cloud_ceiling);
	ClassDB::bind_method(D_METHOD("set_cloud_scale", "scale"), &VolumetricCloud::set_cloud_scale);
	ClassDB::bind_method(D_METHOD("get_cloud_scale"), &VolumetricCloud::get_cloud_scale);
	ClassDB::bind_method(D_METHOD("set_weather_noise_scale", "scale_m"), &VolumetricCloud::set_weather_noise_scale);
	ClassDB::bind_method(D_METHOD("get_weather_noise_scale"), &VolumetricCloud::get_weather_noise_scale);
	ClassDB::bind_method(D_METHOD("set_shape_noise_scale", "scale_m"), &VolumetricCloud::set_shape_noise_scale);
	ClassDB::bind_method(D_METHOD("get_shape_noise_scale"), &VolumetricCloud::get_shape_noise_scale);
	ClassDB::bind_method(D_METHOD("set_detail_noise_scale", "scale_m"), &VolumetricCloud::set_detail_noise_scale);
	ClassDB::bind_method(D_METHOD("get_detail_noise_scale"), &VolumetricCloud::get_detail_noise_scale);
	ClassDB::bind_method(D_METHOD("set_vertical_noise_detail", "detail"), &VolumetricCloud::set_vertical_noise_detail);
	ClassDB::bind_method(D_METHOD("get_vertical_noise_detail"), &VolumetricCloud::get_vertical_noise_detail);

	ClassDB::bind_method(D_METHOD("set_detail_erosion", "erosion"), &VolumetricCloud::set_detail_erosion);
	ClassDB::bind_method(D_METHOD("get_detail_erosion"), &VolumetricCloud::get_detail_erosion);
	ClassDB::bind_method(D_METHOD("set_detail_inversion_height", "height"), &VolumetricCloud::set_detail_inversion_height);
	ClassDB::bind_method(D_METHOD("get_detail_inversion_height"), &VolumetricCloud::get_detail_inversion_height);
	ClassDB::bind_method(D_METHOD("set_coverage_density_influence", "influence"), &VolumetricCloud::set_coverage_density_influence);
	ClassDB::bind_method(D_METHOD("get_coverage_density_influence"), &VolumetricCloud::get_coverage_density_influence);
	ClassDB::bind_method(D_METHOD("set_curl_strength", "strength"), &VolumetricCloud::set_curl_strength);
	ClassDB::bind_method(D_METHOD("get_curl_strength"), &VolumetricCloud::get_curl_strength);
	ClassDB::bind_method(D_METHOD("set_cloud_type_influence", "influence"), &VolumetricCloud::set_cloud_type_influence);
	ClassDB::bind_method(D_METHOD("get_cloud_type_influence"), &VolumetricCloud::get_cloud_type_influence);
	ClassDB::bind_method(D_METHOD("set_cloud_type_scale", "scale"), &VolumetricCloud::set_cloud_type_scale);
	ClassDB::bind_method(D_METHOD("get_cloud_type_scale"), &VolumetricCloud::get_cloud_type_scale);
	ClassDB::bind_method(D_METHOD("set_cloud_type_bias", "bias"), &VolumetricCloud::set_cloud_type_bias);
	ClassDB::bind_method(D_METHOD("get_cloud_type_bias"), &VolumetricCloud::get_cloud_type_bias);
	ClassDB::bind_method(D_METHOD("set_cloud_type_contrast", "contrast"), &VolumetricCloud::set_cloud_type_contrast);
	ClassDB::bind_method(D_METHOD("get_cloud_type_contrast"), &VolumetricCloud::get_cloud_type_contrast);

	ClassDB::bind_method(D_METHOD("set_weather_map_as_mask", "enabled"), &VolumetricCloud::set_weather_map_as_mask);
	ClassDB::bind_method(D_METHOD("is_weather_map_as_mask"), &VolumetricCloud::is_weather_map_as_mask);
	ClassDB::bind_method(D_METHOD("set_weather_map_world_size", "size_m"), &VolumetricCloud::set_weather_map_world_size);
	ClassDB::bind_method(D_METHOD("get_weather_map_world_size"), &VolumetricCloud::get_weather_map_world_size);

	ClassDB::bind_method(D_METHOD("set_light_absorption", "absorption"), &VolumetricCloud::set_light_absorption);
	ClassDB::bind_method(D_METHOD("get_light_absorption"), &VolumetricCloud::get_light_absorption);
	ClassDB::bind_method(D_METHOD("set_powder_strength", "strength"), &VolumetricCloud::set_powder_strength);
	ClassDB::bind_method(D_METHOD("get_powder_strength"), &VolumetricCloud::get_powder_strength);
	ClassDB::bind_method(D_METHOD("set_anisotropy", "anisotropy"), &VolumetricCloud::set_anisotropy);
	ClassDB::bind_method(D_METHOD("get_anisotropy"), &VolumetricCloud::get_anisotropy);
	ClassDB::bind_method(D_METHOD("set_back_anisotropy", "anisotropy"), &VolumetricCloud::set_back_anisotropy);
	ClassDB::bind_method(D_METHOD("get_back_anisotropy"), &VolumetricCloud::get_back_anisotropy);
	ClassDB::bind_method(D_METHOD("set_multi_scatter_octaves", "octaves"), &VolumetricCloud::set_multi_scatter_octaves);
	ClassDB::bind_method(D_METHOD("get_multi_scatter_octaves"), &VolumetricCloud::get_multi_scatter_octaves);
	ClassDB::bind_method(D_METHOD("set_ambient_occlusion_strength", "strength"), &VolumetricCloud::set_ambient_occlusion_strength);
	ClassDB::bind_method(D_METHOD("get_ambient_occlusion_strength"), &VolumetricCloud::get_ambient_occlusion_strength);
	ClassDB::bind_method(D_METHOD("set_silver_lining_intensity", "intensity"), &VolumetricCloud::set_silver_lining_intensity);
	ClassDB::bind_method(D_METHOD("get_silver_lining_intensity"), &VolumetricCloud::get_silver_lining_intensity);
	ClassDB::bind_method(D_METHOD("set_ambient_color", "color"), &VolumetricCloud::set_ambient_color);
	ClassDB::bind_method(D_METHOD("get_ambient_color"), &VolumetricCloud::get_ambient_color);
	ClassDB::bind_method(D_METHOD("set_ambient_sky_affect", "affect"), &VolumetricCloud::set_ambient_sky_affect);
	ClassDB::bind_method(D_METHOD("get_ambient_sky_affect"), &VolumetricCloud::get_ambient_sky_affect);
	ClassDB::bind_method(D_METHOD("set_aerial_perspective_distance", "distance"), &VolumetricCloud::set_aerial_perspective_distance);
	ClassDB::bind_method(D_METHOD("get_aerial_perspective_distance"), &VolumetricCloud::get_aerial_perspective_distance);
	ClassDB::bind_method(D_METHOD("set_sky_ibl_enabled", "enabled"), &VolumetricCloud::set_sky_ibl_enabled);
	ClassDB::bind_method(D_METHOD("is_sky_ibl_enabled"), &VolumetricCloud::is_sky_ibl_enabled);
	ClassDB::bind_method(D_METHOD("set_sky_reflection_affect", "affect"), &VolumetricCloud::set_sky_reflection_affect);
	ClassDB::bind_method(D_METHOD("get_sky_reflection_affect"), &VolumetricCloud::get_sky_reflection_affect);
	ClassDB::bind_method(D_METHOD("set_sky_ambient_affect", "affect"), &VolumetricCloud::set_sky_ambient_affect);
	ClassDB::bind_method(D_METHOD("get_sky_ambient_affect"), &VolumetricCloud::get_sky_ambient_affect);

	ClassDB::bind_method(D_METHOD("set_wind_direction", "direction"), &VolumetricCloud::set_wind_direction);
	ClassDB::bind_method(D_METHOD("get_wind_direction"), &VolumetricCloud::get_wind_direction);
	ClassDB::bind_method(D_METHOD("set_wind_speed", "speed"), &VolumetricCloud::set_wind_speed);
	ClassDB::bind_method(D_METHOD("get_wind_speed"), &VolumetricCloud::get_wind_speed);
	ClassDB::bind_method(D_METHOD("set_detail_wind_speed", "speed"), &VolumetricCloud::set_detail_wind_speed);
	ClassDB::bind_method(D_METHOD("get_detail_wind_speed"), &VolumetricCloud::get_detail_wind_speed);

	ClassDB::bind_method(D_METHOD("set_cast_shadows", "enabled"), &VolumetricCloud::set_cast_shadows);
	ClassDB::bind_method(D_METHOD("is_casting_shadows"), &VolumetricCloud::is_casting_shadows);
	ClassDB::bind_method(D_METHOD("set_shadow_map_size", "size"), &VolumetricCloud::set_shadow_map_size);
	ClassDB::bind_method(D_METHOD("get_shadow_map_size"), &VolumetricCloud::get_shadow_map_size);
	ClassDB::bind_method(D_METHOD("set_shadow_coverage_radius", "radius"), &VolumetricCloud::set_shadow_coverage_radius);
	ClassDB::bind_method(D_METHOD("get_shadow_coverage_radius"), &VolumetricCloud::get_shadow_coverage_radius);
	ClassDB::bind_method(D_METHOD("set_shadow_strength", "strength"), &VolumetricCloud::set_shadow_strength);
	ClassDB::bind_method(D_METHOD("get_shadow_strength"), &VolumetricCloud::get_shadow_strength);
	ClassDB::bind_method(D_METHOD("set_shadow_pcf_filter", "enabled"), &VolumetricCloud::set_shadow_pcf_filter);
	ClassDB::bind_method(D_METHOD("get_shadow_pcf_filter"), &VolumetricCloud::get_shadow_pcf_filter);
	ClassDB::bind_method(D_METHOD("set_god_rays_enabled", "enabled"), &VolumetricCloud::set_god_rays_enabled);
	ClassDB::bind_method(D_METHOD("is_god_rays_enabled"), &VolumetricCloud::is_god_rays_enabled);
	ClassDB::bind_method(D_METHOD("set_god_rays_intensity", "intensity"), &VolumetricCloud::set_god_rays_intensity);
	ClassDB::bind_method(D_METHOD("get_god_rays_intensity"), &VolumetricCloud::get_god_rays_intensity);
	ClassDB::bind_method(D_METHOD("set_god_rays_density", "density"), &VolumetricCloud::set_god_rays_density);
	ClassDB::bind_method(D_METHOD("get_god_rays_density"), &VolumetricCloud::get_god_rays_density);
	ClassDB::bind_method(D_METHOD("set_god_rays_max_distance", "distance_m"), &VolumetricCloud::set_god_rays_max_distance);
	ClassDB::bind_method(D_METHOD("get_god_rays_max_distance"), &VolumetricCloud::get_god_rays_max_distance);
	ClassDB::bind_method(D_METHOD("set_god_rays_threshold", "threshold"), &VolumetricCloud::set_god_rays_threshold);
	ClassDB::bind_method(D_METHOD("get_god_rays_threshold"), &VolumetricCloud::get_god_rays_threshold);
	ClassDB::bind_method(D_METHOD("set_god_rays_shadow_darkening", "darkening"), &VolumetricCloud::set_god_rays_shadow_darkening);
	ClassDB::bind_method(D_METHOD("get_god_rays_shadow_darkening"), &VolumetricCloud::get_god_rays_shadow_darkening);

	ClassDB::bind_method(D_METHOD("set_resolution_scale", "scale"), &VolumetricCloud::set_resolution_scale);
	ClassDB::bind_method(D_METHOD("get_resolution_scale"), &VolumetricCloud::get_resolution_scale);
	ClassDB::bind_method(D_METHOD("set_checkerboard_rendering", "enabled"), &VolumetricCloud::set_checkerboard_rendering);
	ClassDB::bind_method(D_METHOD("is_checkerboard_rendering"), &VolumetricCloud::is_checkerboard_rendering);
	ClassDB::bind_method(D_METHOD("set_max_steps", "steps"), &VolumetricCloud::set_max_steps);
	ClassDB::bind_method(D_METHOD("get_max_steps"), &VolumetricCloud::get_max_steps);
	ClassDB::bind_method(D_METHOD("set_light_steps", "steps"), &VolumetricCloud::set_light_steps);
	ClassDB::bind_method(D_METHOD("get_light_steps"), &VolumetricCloud::get_light_steps);
	ClassDB::bind_method(D_METHOD("set_temporal_blend", "blend"), &VolumetricCloud::set_temporal_blend);
	ClassDB::bind_method(D_METHOD("get_temporal_blend"), &VolumetricCloud::get_temporal_blend);
	ClassDB::bind_method(D_METHOD("set_spatial_denoise_strength", "strength"), &VolumetricCloud::set_spatial_denoise_strength);
	ClassDB::bind_method(D_METHOD("get_spatial_denoise_strength"), &VolumetricCloud::get_spatial_denoise_strength);
	ClassDB::bind_method(D_METHOD("set_sky_baked_resolution", "resolution"), &VolumetricCloud::set_sky_baked_resolution);
	ClassDB::bind_method(D_METHOD("get_sky_baked_resolution"), &VolumetricCloud::get_sky_baked_resolution);
	ClassDB::bind_method(D_METHOD("set_sky_baked_update_frames", "frames"), &VolumetricCloud::set_sky_baked_update_frames);
	ClassDB::bind_method(D_METHOD("get_sky_baked_update_frames"), &VolumetricCloud::get_sky_baked_update_frames);

	ClassDB::bind_method(D_METHOD("set_weather_map", "texture"), &VolumetricCloud::set_weather_map);
	ClassDB::bind_method(D_METHOD("get_weather_map"), &VolumetricCloud::get_weather_map);
	ClassDB::bind_method(D_METHOD("set_height_profile_1", "texture"), &VolumetricCloud::set_height_profile_1);
	ClassDB::bind_method(D_METHOD("get_height_profile_1"), &VolumetricCloud::get_height_profile_1);
	ClassDB::bind_method(D_METHOD("set_height_profile_2", "texture"), &VolumetricCloud::set_height_profile_2);
	ClassDB::bind_method(D_METHOD("get_height_profile_2"), &VolumetricCloud::get_height_profile_2);
	ClassDB::bind_method(D_METHOD("set_shape_noise", "texture"), &VolumetricCloud::set_shape_noise);
	ClassDB::bind_method(D_METHOD("get_shape_noise"), &VolumetricCloud::get_shape_noise);
	ClassDB::bind_method(D_METHOD("set_detail_noise", "texture"), &VolumetricCloud::set_detail_noise);
	ClassDB::bind_method(D_METHOD("get_detail_noise"), &VolumetricCloud::get_detail_noise);

	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "enabled"), "set_enabled", "is_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "render_mode", PROPERTY_HINT_ENUM, "Sky-Baked (Low Cost),Volumetric (Real-Time 3D)"), "set_render_mode", "get_render_mode");

	ADD_GROUP("Shape & Layer", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "coverage", PROPERTY_HINT_RANGE, "0,1,0.005"), "set_coverage", "get_coverage");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "density", PROPERTY_HINT_RANGE, "0,1,0.002,or_greater"), "set_density", "get_density");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sharpness", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_sharpness", "get_sharpness");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_floor", PROPERTY_HINT_RANGE, "-500,15000,10,or_greater,suffix:m"), "set_cloud_floor", "get_cloud_floor");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_ceiling", PROPERTY_HINT_RANGE, "100,30000,10,or_greater,suffix:m"), "set_cloud_ceiling", "get_cloud_ceiling");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_scale", PROPERTY_HINT_RANGE, "0.01,4,0.01,or_greater"), "set_cloud_scale", "get_cloud_scale");
	ADD_SUBGROUP("Noise Scales", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "weather_noise_scale", PROPERTY_HINT_RANGE, "5000,200000,500,or_greater,suffix:m"), "set_weather_noise_scale", "get_weather_noise_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "shape_noise_scale", PROPERTY_HINT_RANGE, "500,60000,100,or_greater,suffix:m"), "set_shape_noise_scale", "get_shape_noise_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_noise_scale", PROPERTY_HINT_RANGE, "100,10000,25,or_greater,suffix:m"), "set_detail_noise_scale", "get_detail_noise_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "vertical_noise_detail", PROPERTY_HINT_RANGE, "0.1,16,0.05,or_greater"), "set_vertical_noise_detail", "get_vertical_noise_detail");

	ADD_GROUP("Nubis Detail & Cloud Type", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_erosion", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_detail_erosion", "get_detail_erosion");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_inversion_height", PROPERTY_HINT_RANGE, "0,20,0.1"), "set_detail_inversion_height", "get_detail_inversion_height");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "coverage_density_influence", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_coverage_density_influence", "get_coverage_density_influence");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "curl_strength", PROPERTY_HINT_RANGE, "0,2,0.01"), "set_curl_strength", "get_curl_strength");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_type_influence", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_cloud_type_influence", "get_cloud_type_influence");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_type_scale", PROPERTY_HINT_RANGE, "0.05,4,0.01,or_greater"), "set_cloud_type_scale", "get_cloud_type_scale");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_type_bias", PROPERTY_HINT_RANGE, "-0.5,0.5,0.01"), "set_cloud_type_bias", "get_cloud_type_bias");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "cloud_type_contrast", PROPERTY_HINT_RANGE, "0.5,8,0.05"), "set_cloud_type_contrast", "get_cloud_type_contrast");

	ADD_GROUP("Lighting & Scattering", "");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "light_absorption", PROPERTY_HINT_RANGE, "0.05,4,0.01,or_greater"), "set_light_absorption", "get_light_absorption");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "powder_strength", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_powder_strength", "get_powder_strength");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "anisotropy", PROPERTY_HINT_RANGE, "0,0.95,0.01"), "set_anisotropy", "get_anisotropy");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "back_anisotropy", PROPERTY_HINT_RANGE, "-0.9,0,0.01"), "set_back_anisotropy", "get_back_anisotropy");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "multi_scatter_octaves", PROPERTY_HINT_RANGE, "1,4,1"), "set_multi_scatter_octaves", "get_multi_scatter_octaves");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "ambient_occlusion_strength", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_ambient_occlusion_strength", "get_ambient_occlusion_strength");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "silver_lining_intensity", PROPERTY_HINT_RANGE, "0,2,0.01"), "set_silver_lining_intensity", "get_silver_lining_intensity");
	ADD_PROPERTY(PropertyInfo(Variant::COLOR, "ambient_color", PROPERTY_HINT_COLOR_NO_ALPHA), "set_ambient_color", "get_ambient_color");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "ambient_sky_affect", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_ambient_sky_affect", "get_ambient_sky_affect");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "aerial_perspective_distance", PROPERTY_HINT_RANGE, "1000,300000,500,or_greater,suffix:m"), "set_aerial_perspective_distance", "get_aerial_perspective_distance");

	ADD_SUBGROUP("Sky IBL", "sky_");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "sky_ibl_enabled"), "set_sky_ibl_enabled", "is_sky_ibl_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sky_reflection_affect", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_sky_reflection_affect", "get_sky_reflection_affect");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sky_ambient_affect", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_sky_ambient_affect", "get_sky_ambient_affect");

	ADD_GROUP("Wind", "");
	ADD_PROPERTY(PropertyInfo(Variant::VECTOR2, "wind_direction"), "set_wind_direction", "get_wind_direction");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "wind_speed", PROPERTY_HINT_RANGE, "0,300,0.5,or_greater,suffix:m/s"), "set_wind_speed", "get_wind_speed");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "detail_wind_speed", PROPERTY_HINT_RANGE, "0,100,0.5,or_greater,suffix:m/s"), "set_detail_wind_speed", "get_detail_wind_speed");

	ADD_GROUP("Shadows & God Rays", "");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "cast_shadows"), "set_cast_shadows", "is_casting_shadows");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "shadow_map_size", PROPERTY_HINT_ENUM, "256:256,512:512,1024:1024"), "set_shadow_map_size", "get_shadow_map_size");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "shadow_coverage_radius", PROPERTY_HINT_RANGE, "50,64000,50,or_greater,suffix:m"), "set_shadow_coverage_radius", "get_shadow_coverage_radius");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "shadow_strength", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_shadow_strength", "get_shadow_strength");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "shadow_pcf_filter"), "set_shadow_pcf_filter", "get_shadow_pcf_filter");
	ADD_SUBGROUP("God Rays", "god_rays_");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "god_rays_enabled"), "set_god_rays_enabled", "is_god_rays_enabled");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "god_rays_intensity", PROPERTY_HINT_RANGE, "0,3,0.02,or_greater"), "set_god_rays_intensity", "get_god_rays_intensity");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "god_rays_density", PROPERTY_HINT_RANGE, "0,4,0.02"), "set_god_rays_density", "get_god_rays_density");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "god_rays_max_distance", PROPERTY_HINT_RANGE, "500,40000,250,or_greater,suffix:m"), "set_god_rays_max_distance", "get_god_rays_max_distance");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "god_rays_threshold", PROPERTY_HINT_RANGE, "0,0.85,0.01"), "set_god_rays_threshold", "get_god_rays_threshold");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "god_rays_shadow_darkening", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_god_rays_shadow_darkening", "get_god_rays_shadow_darkening");

	ADD_GROUP("Quality & Denoising", "");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "resolution_scale", PROPERTY_HINT_ENUM, "Half,Quarter,Eighth"), "set_resolution_scale", "get_resolution_scale");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "checkerboard_rendering"), "set_checkerboard_rendering", "is_checkerboard_rendering");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "max_steps", PROPERTY_HINT_RANGE, "16,256,1"), "set_max_steps", "get_max_steps");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "light_steps", PROPERTY_HINT_RANGE, "2,16,1"), "set_light_steps", "get_light_steps");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "temporal_blend", PROPERTY_HINT_RANGE, "0,0.98,0.01"), "set_temporal_blend", "get_temporal_blend");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "spatial_denoise_strength", PROPERTY_HINT_RANGE, "0,1,0.01"), "set_spatial_denoise_strength", "get_spatial_denoise_strength");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "sky_baked_resolution", PROPERTY_HINT_ENUM, "512:512,768:768,1024:1024"), "set_sky_baked_resolution", "get_sky_baked_resolution");
	ADD_PROPERTY(PropertyInfo(Variant::INT, "sky_baked_update_frames", PROPERTY_HINT_ENUM, "16:16,32:32,64:64"), "set_sky_baked_update_frames", "get_sky_baked_update_frames");

	ADD_GROUP("Custom Shaping & Textures", "");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "weather_map", PROPERTY_HINT_RESOURCE_TYPE, Texture2D::get_class_static()), "set_weather_map", "get_weather_map");
	ADD_PROPERTY(PropertyInfo(Variant::BOOL, "weather_map_as_mask"), "set_weather_map_as_mask", "is_weather_map_as_mask");
	ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "weather_map_world_size", PROPERTY_HINT_RANGE, "500,200000,500,or_greater,suffix:m"), "set_weather_map_world_size", "get_weather_map_world_size");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "height_profile_1", PROPERTY_HINT_RESOURCE_TYPE, Texture2D::get_class_static()), "set_height_profile_1", "get_height_profile_1");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "height_profile_2", PROPERTY_HINT_RESOURCE_TYPE, Texture2D::get_class_static()), "set_height_profile_2", "get_height_profile_2");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "shape_noise", PROPERTY_HINT_RESOURCE_TYPE, Texture3D::get_class_static()), "set_shape_noise", "get_shape_noise");
	ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "detail_noise", PROPERTY_HINT_RESOURCE_TYPE, Texture3D::get_class_static()), "set_detail_noise", "get_detail_noise");

	BIND_ENUM_CONSTANT(RENDER_MODE_SKY_BAKED);
	BIND_ENUM_CONSTANT(RENDER_MODE_VOLUMETRIC);

	BIND_ENUM_CONSTANT(RESOLUTION_HALF);
	BIND_ENUM_CONSTANT(RESOLUTION_QUARTER);
	BIND_ENUM_CONSTANT(RESOLUTION_EIGHTH);
}

VolumetricCloud::VolumetricCloud() {
	if (RS::get_singleton()) {
		cloud_rid = RS::get_singleton()->volumetric_cloud_create();
		_sync_params();
	}
}

VolumetricCloud::~VolumetricCloud() {
	auto disconnect_tex = [&](auto &p_tex) {
		if (p_tex.is_valid()) {
			p_tex->disconnect_changed(callable_mp(this, &VolumetricCloud::_on_texture_changed));
		}
	};
	disconnect_tex(weather_map);
	disconnect_tex(height_profile_1);
	disconnect_tex(height_profile_2);
	disconnect_tex(shape_noise);
	disconnect_tex(detail_noise);

	if (cloud_rid.is_valid() && RS::get_singleton()) {
		RS::get_singleton()->free_rid(cloud_rid);
	}
}
