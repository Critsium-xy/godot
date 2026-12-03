/**************************************************************************/
/*  volumetric_cloud.h                                                    */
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

#include "core/io/resource.h"
#include "scene/resources/texture.h"
#include "servers/rendering/rendering_server_types.h"

class VolumetricCloud : public Resource {
	GDCLASS(VolumetricCloud, Resource);

public:
	enum RenderMode {
		RENDER_MODE_SKY_BAKED,
		RENDER_MODE_VOLUMETRIC,
	};

	enum ResolutionScale {
		RESOLUTION_HALF,
		RESOLUTION_QUARTER,
		RESOLUTION_EIGHTH,
	};

private:
	RID cloud_rid;
	RenderingServerTypes::VolumetricCloudParams params;

	// Optional custom texture overrides (null = built-in procedural GPU noise / analytical profiles).
	Ref<Texture2D> weather_map;
	Ref<Texture2D> height_profile_1;
	Ref<Texture2D> height_profile_2;
	Ref<Texture3D> shape_noise;
	Ref<Texture3D> detail_noise;

	void _sync_params();
	void _on_texture_changed();

	template <typename T>
	void _set_texture(Ref<T> &r_slot, RID &r_rid, const Ref<T> &p_tex);

protected:
	void _validate_property(PropertyInfo &p_property) const;
	static void _bind_methods();

public:
	virtual RID get_rid() const override { return cloud_rid; }

	void set_enabled(bool p_enabled);
	bool is_enabled() const;

	void set_render_mode(RenderMode p_mode);
	RenderMode get_render_mode() const;

	void set_coverage(float p_val);
	float get_coverage() const;

	void set_density(float p_val);
	float get_density() const;

	void set_sharpness(float p_val);
	float get_sharpness() const;

	void set_cloud_floor(float p_val);
	float get_cloud_floor() const;

	void set_cloud_ceiling(float p_val);
	float get_cloud_ceiling() const;

	void set_cloud_scale(float p_val);
	float get_cloud_scale() const;

	void set_weather_noise_scale(float p_val);
	float get_weather_noise_scale() const;

	void set_shape_noise_scale(float p_val);
	float get_shape_noise_scale() const;

	void set_detail_noise_scale(float p_val);
	float get_detail_noise_scale() const;

	void set_vertical_noise_detail(float p_val);
	float get_vertical_noise_detail() const;

	void set_detail_erosion(float p_val);
	float get_detail_erosion() const;

	void set_detail_inversion_height(float p_val);
	float get_detail_inversion_height() const;

	void set_coverage_density_influence(float p_val);
	float get_coverage_density_influence() const;

	void set_curl_strength(float p_val);
	float get_curl_strength() const;

	void set_cloud_type_influence(float p_val);
	float get_cloud_type_influence() const;

	void set_cloud_type_scale(float p_val);
	float get_cloud_type_scale() const;

	void set_cloud_type_bias(float p_val);
	float get_cloud_type_bias() const;

	void set_cloud_type_contrast(float p_val);
	float get_cloud_type_contrast() const;

	void set_weather_map_as_mask(bool p_enabled);
	bool is_weather_map_as_mask() const;

	void set_weather_map_world_size(float p_val);
	float get_weather_map_world_size() const;

	void set_light_absorption(float p_val);
	float get_light_absorption() const;

	void set_powder_strength(float p_val);
	float get_powder_strength() const;

	void set_anisotropy(float p_val);
	float get_anisotropy() const;

	void set_back_anisotropy(float p_val);
	float get_back_anisotropy() const;

	void set_multi_scatter_octaves(int p_val);
	int get_multi_scatter_octaves() const;

	void set_ambient_occlusion_strength(float p_val);
	float get_ambient_occlusion_strength() const;

	void set_silver_lining_intensity(float p_val);
	float get_silver_lining_intensity() const;

	void set_ambient_color(Color p_color);
	Color get_ambient_color() const;

	void set_ambient_sky_affect(float p_val);
	float get_ambient_sky_affect() const;

	void set_aerial_perspective_distance(float p_val);
	float get_aerial_perspective_distance() const;

	void set_sky_ibl_enabled(bool p_enabled);
	bool is_sky_ibl_enabled() const;

	void set_sky_reflection_affect(float p_val);
	float get_sky_reflection_affect() const;

	void set_sky_ambient_affect(float p_val);
	float get_sky_ambient_affect() const;

	void set_wind_direction(Vector2 p_dir);
	Vector2 get_wind_direction() const;

	void set_wind_speed(float p_val);
	float get_wind_speed() const;

	void set_detail_wind_speed(float p_val);
	float get_detail_wind_speed() const;

	void set_cast_shadows(bool p_enabled);
	bool is_casting_shadows() const;

	void set_shadow_map_size(int p_size);
	int get_shadow_map_size() const;

	void set_shadow_coverage_radius(float p_val);
	float get_shadow_coverage_radius() const;

	void set_shadow_strength(float p_val);
	float get_shadow_strength() const;

	void set_shadow_pcf_filter(bool p_enable);
	bool get_shadow_pcf_filter() const;

	void set_god_rays_enabled(bool p_enabled);
	bool is_god_rays_enabled() const;

	void set_god_rays_intensity(float p_val);
	float get_god_rays_intensity() const;

	void set_god_rays_density(float p_val);
	float get_god_rays_density() const;

	void set_god_rays_max_distance(float p_val);
	float get_god_rays_max_distance() const;

	void set_god_rays_threshold(float p_val);
	float get_god_rays_threshold() const;

	void set_god_rays_shadow_darkening(float p_val);
	float get_god_rays_shadow_darkening() const;

	void set_resolution_scale(ResolutionScale p_scale);
	ResolutionScale get_resolution_scale() const;

	void set_checkerboard_rendering(bool p_enabled);
	bool is_checkerboard_rendering() const;

	void set_max_steps(int p_steps);
	int get_max_steps() const;

	void set_light_steps(int p_steps);
	int get_light_steps() const;

	void set_temporal_blend(float p_val);
	float get_temporal_blend() const;

	void set_spatial_denoise_strength(float p_val);
	float get_spatial_denoise_strength() const;

	void set_sky_baked_resolution(int p_res);
	int get_sky_baked_resolution() const;

	void set_sky_baked_update_frames(int p_frames);
	int get_sky_baked_update_frames() const;

	void set_weather_map(const Ref<Texture2D> &p_tex);
	Ref<Texture2D> get_weather_map() const;

	void set_height_profile_1(const Ref<Texture2D> &p_tex);
	Ref<Texture2D> get_height_profile_1() const;

	void set_height_profile_2(const Ref<Texture2D> &p_tex);
	Ref<Texture2D> get_height_profile_2() const;

	void set_shape_noise(const Ref<Texture3D> &p_tex);
	Ref<Texture3D> get_shape_noise() const;

	void set_detail_noise(const Ref<Texture3D> &p_tex);
	Ref<Texture3D> get_detail_noise() const;

	VolumetricCloud();
	~VolumetricCloud();
};

VARIANT_ENUM_CAST(VolumetricCloud::RenderMode);
VARIANT_ENUM_CAST(VolumetricCloud::ResolutionScale);
