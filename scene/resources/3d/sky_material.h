/**************************************************************************/
/*  sky_material.h                                                        */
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

#include "core/templates/rid.h"
#include "scene/resources/material.h"

class ProceduralSkyMaterial : public Material {
	GDCLASS(ProceduralSkyMaterial, Material);

private:
	Color sky_top_color;
	Color sky_horizon_color;
	float sky_curve = 0.0f;
	float sky_energy_multiplier = 0.0f;
	Ref<Texture2D> sky_cover;
	Color sky_cover_modulate;

	Color ground_bottom_color;
	Color ground_horizon_color;
	float ground_curve = 0.0f;
	float ground_energy_multiplier = 0.0f;

	float sun_angle_max = 0.0f;
	float sun_curve = 0.0f;
	bool use_debanding = true;
	float global_energy_multiplier = 1.0f;

	static Mutex shader_mutex;
	static RID shader_cache[4];
	static void _update_shader(bool p_use_debanding, bool p_use_sky_cover);
	mutable bool shader_set = false;

	RID get_shader_cache() const;

protected:
	static void _bind_methods();
	void _validate_property(PropertyInfo &property) const;

public:
	void set_sky_top_color(const Color &p_sky_top);
	Color get_sky_top_color() const;

	void set_sky_horizon_color(const Color &p_sky_horizon);
	Color get_sky_horizon_color() const;

	void set_sky_curve(float p_curve);
	float get_sky_curve() const;

	void set_sky_energy_multiplier(float p_multiplier);
	float get_sky_energy_multiplier() const;

	void set_sky_cover(const Ref<Texture2D> &p_sky_cover);
	Ref<Texture2D> get_sky_cover() const;

	void set_sky_cover_modulate(const Color &p_sky_cover_modulate);
	Color get_sky_cover_modulate() const;

	void set_ground_bottom_color(const Color &p_ground_bottom);
	Color get_ground_bottom_color() const;

	void set_ground_horizon_color(const Color &p_ground_horizon);
	Color get_ground_horizon_color() const;

	void set_ground_curve(float p_curve);
	float get_ground_curve() const;

	void set_ground_energy_multiplier(float p_energy);
	float get_ground_energy_multiplier() const;

	void set_sun_angle_max(float p_angle);
	float get_sun_angle_max() const;

	void set_sun_curve(float p_curve);
	float get_sun_curve() const;

	void set_use_debanding(bool p_use_debanding);
	bool get_use_debanding() const;

	void set_energy_multiplier(float p_multiplier);
	float get_energy_multiplier() const;

	virtual Shader::Mode get_shader_mode() const override;
	virtual RID get_shader_rid() const override;
	virtual RID get_rid() const override;

	static void cleanup_shader();

	ProceduralSkyMaterial();
	~ProceduralSkyMaterial();
};

//////////////////////////////////////////////////////
/* PanoramaSkyMaterial */

class PanoramaSkyMaterial : public Material {
	GDCLASS(PanoramaSkyMaterial, Material);

private:
	Ref<Texture2D> panorama;
	float energy_multiplier = 1.0f;

	static Mutex shader_mutex;
	static RID shader_cache[2];
	static void _update_shader(bool p_filter);
	mutable bool shader_set = false;

	bool filter = true;

protected:
	static void _bind_methods();

public:
	void set_panorama(const Ref<Texture2D> &p_panorama);
	Ref<Texture2D> get_panorama() const;

	void set_filtering_enabled(bool p_enabled);
	bool is_filtering_enabled() const;

	void set_energy_multiplier(float p_multiplier);
	float get_energy_multiplier() const;

	virtual Shader::Mode get_shader_mode() const override;
	virtual RID get_shader_rid() const override;
	virtual RID get_rid() const override;

	static void cleanup_shader();

	PanoramaSkyMaterial();
	~PanoramaSkyMaterial();
};

//////////////////////////////////////////////////////
/* PanoramaSkyMaterial */

class PhysicalSkyMaterial : public Material {
	GDCLASS(PhysicalSkyMaterial, Material);

private:
	static Mutex shader_mutex;
	static RID shader_cache[4];

	RID get_shader_cache() const;

	float rayleigh = 0.0f;
	Color rayleigh_color;
	float mie = 0.0f;
	float mie_eccentricity = 0.0f;
	Color mie_color;
	float turbidity = 0.0f;
	float sun_disk_scale = 0.0f;
	Color ground_color;
	float energy_multiplier = 1.0f;
	bool use_debanding = true;
	Ref<Texture2D> night_sky;
	static void _update_shader(bool p_use_debanding, bool p_use_night_sky);
	mutable bool shader_set = false;

protected:
	static void _bind_methods();
	void _validate_property(PropertyInfo &property) const;

public:
	void set_rayleigh_coefficient(float p_rayleigh);
	float get_rayleigh_coefficient() const;

	void set_rayleigh_color(Color p_rayleigh_color);
	Color get_rayleigh_color() const;

	void set_turbidity(float p_turbidity);
	float get_turbidity() const;

	void set_mie_coefficient(float p_mie);
	float get_mie_coefficient() const;

	void set_mie_eccentricity(float p_eccentricity);
	float get_mie_eccentricity() const;

	void set_mie_color(Color p_mie_color);
	Color get_mie_color() const;

	void set_sun_disk_scale(float p_sun_disk_scale);
	float get_sun_disk_scale() const;

	void set_ground_color(Color p_ground_color);
	Color get_ground_color() const;

	void set_energy_multiplier(float p_multiplier);
	float get_energy_multiplier() const;

	void set_exposure_value(float p_exposure);
	float get_exposure_value() const;

	void set_use_debanding(bool p_use_debanding);
	bool get_use_debanding() const;

	void set_night_sky(const Ref<Texture2D> &p_night_sky);
	Ref<Texture2D> get_night_sky() const;

	virtual Shader::Mode get_shader_mode() const override;
	virtual RID get_shader_rid() const override;

	static void cleanup_shader();
	virtual RID get_rid() const override;

	PhysicalSkyMaterial();
	~PhysicalSkyMaterial();
};

//////////////////////////////////////////////////////
/* AtmosphereSkyMaterial */

class AtmosphereSkyMaterial : public Material {
	GDCLASS(AtmosphereSkyMaterial, Material);

private:
	static Mutex shader_mutex;
	static RID shader_cache[8];

	RID get_shader_cache() const;
	static void _update_shader(bool p_use_debanding, bool p_use_star_texture, bool p_use_moon_texture);
	void _sync_atmosphere_params() const;
	void _bind_atmosphere_luts() const;

	// Atmosphere physical parameters (synced to AtmosphereRD LUTs).
	float rayleigh_scale = 1.0f;
	Color rayleigh_tint = Color(1.0f, 1.0f, 1.0f, 1.0f);
	float rayleigh_height_scale_km = 8.0f;

	float mie_scale = 1.0f;
	float mie_anisotropy = 0.8f;
	Color mie_tint = Color(1.0f, 1.0f, 1.0f, 1.0f);
	float mie_height_scale_km = 1.2f;

	float ozone_density = 1.35f;
	float multi_scatter_factor = 1.0f;
	Color ground_albedo = Color(0.3f, 0.3f, 0.3f, 1.0f);
	float min_lut_altitude = 200.0f;
	float altitude_scale = 1.0f;

	// Blue Hour / Twilight controls.
	float twilight_exposure_boost = 1.0f;
	Color twilight_tint = Color(1.0f, 0.92f, 1.08f, 1.0f);

	// Overcast controls.
	float overcast_amount = 0.0f;
	float overcast_min_brightness = 0.45f;

	// Sun & exposure controls.
	float sun_disk_scale = 1.0f;
	float sun_glow_intensity = 2.0f;
	float energy_multiplier = 1.0f;
	bool use_debanding = true;

	// Night sky & moon controls.
	Color night_zenith_color = Color(0.012f, 0.018f, 0.042f, 1.0f);
	Color night_horizon_color = Color(0.030f, 0.045f, 0.085f, 1.0f);
	float night_energy = 1.0f;

	float star_density = 1.0f;
	float star_brightness = 0.6f;
	float star_color_variation = 0.4f;
	float twinkle_speed = 1.5f;
	Ref<Texture2D> star_texture;

	float moon_disk_scale = 1.0f;
	float moon_luminance_intensity = 1.5f;
	float moon_glow_intensity = 0.35f;
	Color moon_glow_color = Color(0.55f, 0.68f, 0.92f, 1.0f);
	Ref<Texture2D> moon_texture;

	mutable bool shader_set = false;
	mutable bool luts_bound = false;
	mutable bool params_synced = false;

protected:
	static void _bind_methods();

public:
	void set_rayleigh_scale(float p_val);
	float get_rayleigh_scale() const;

	void set_rayleigh_tint(Color p_color);
	Color get_rayleigh_tint() const;

	void set_rayleigh_height_scale_km(float p_val);
	float get_rayleigh_height_scale_km() const;

	void set_mie_scale(float p_val);
	float get_mie_scale() const;

	void set_mie_anisotropy(float p_val);
	float get_mie_anisotropy() const;

	void set_mie_tint(Color p_color);
	Color get_mie_tint() const;

	void set_mie_height_scale_km(float p_val);
	float get_mie_height_scale_km() const;

	void set_ozone_density(float p_val);
	float get_ozone_density() const;

	void set_multi_scatter_factor(float p_val);
	float get_multi_scatter_factor() const;

	void set_ground_albedo(Color p_color);
	Color get_ground_albedo() const;

	void set_min_lut_altitude(float p_val);
	float get_min_lut_altitude() const;

	void set_altitude_scale(float p_val);
	float get_altitude_scale() const;

	void set_twilight_exposure_boost(float p_val);
	float get_twilight_exposure_boost() const;

	void set_twilight_tint(Color p_color);
	Color get_twilight_tint() const;

	void set_overcast_amount(float p_val);
	float get_overcast_amount() const;

	void set_overcast_min_brightness(float p_val);
	float get_overcast_min_brightness() const;

	void set_sun_disk_scale(float p_val);
	float get_sun_disk_scale() const;

	void set_sun_glow_intensity(float p_val);
	float get_sun_glow_intensity() const;

	void set_energy_multiplier(float p_val);
	float get_energy_multiplier() const;

	void set_use_debanding(bool p_enabled);
	bool get_use_debanding() const;

	void set_night_zenith_color(Color p_color);
	Color get_night_zenith_color() const;

	void set_night_horizon_color(Color p_color);
	Color get_night_horizon_color() const;

	void set_night_energy(float p_val);
	float get_night_energy() const;

	void set_star_density(float p_val);
	float get_star_density() const;

	void set_star_brightness(float p_val);
	float get_star_brightness() const;

	void set_star_color_variation(float p_val);
	float get_star_color_variation() const;

	void set_twinkle_speed(float p_val);
	float get_twinkle_speed() const;

	void set_star_texture(const Ref<Texture2D> &p_tex);
	Ref<Texture2D> get_star_texture() const;

	void set_moon_disk_scale(float p_val);
	float get_moon_disk_scale() const;

	void set_moon_luminance_intensity(float p_val);
	float get_moon_luminance_intensity() const;

	void set_moon_glow_intensity(float p_val);
	float get_moon_glow_intensity() const;

	void set_moon_glow_color(Color p_color);
	Color get_moon_glow_color() const;

	void set_moon_texture(const Ref<Texture2D> &p_tex);
	Ref<Texture2D> get_moon_texture() const;

	virtual Shader::Mode get_shader_mode() const override;
	virtual RID get_shader_rid() const override;
	virtual RID get_rid() const override;

	static void cleanup_shader();

	AtmosphereSkyMaterial();
	~AtmosphereSkyMaterial();
};
