/**************************************************************************/
/*  atmosphere.cpp                                                        */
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

#include "atmosphere.h"

#include "servers/rendering/renderer_rd/storage_rd/texture_storage.h"

using namespace RendererRD;

AtmosphereRD *AtmosphereRD::singleton = nullptr;

AtmosphereRD::AtmosphereRD() {
	singleton = this;
}

AtmosphereRD::~AtmosphereRD() {
	cleanup();
	if (singleton == this) {
		singleton = nullptr;
	}
}

void AtmosphereRD::init() {
	if (initialized) {
		return;
	}

	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL(rd);

	Vector<String> modes;
	modes.push_back("");

	transmittance_shader.initialize(modes);
	transmittance_shader_version = transmittance_shader.version_create();
	RID trans_sh = transmittance_shader.version_get_shader(transmittance_shader_version, 0);
	transmittance_pipeline = rd->compute_pipeline_create(trans_sh);

	multiscatter_shader.initialize(modes);
	multiscatter_shader_version = multiscatter_shader.version_create();
	RID ms_sh = multiscatter_shader.version_get_shader(multiscatter_shader_version, 0);
	multiscatter_pipeline = rd->compute_pipeline_create(ms_sh);

	sky_shader.initialize(modes);
	sky_shader_version = sky_shader.version_create();
	RID sky_sh = sky_shader.version_get_shader(sky_shader_version, 0);
	sky_pipeline = rd->compute_pipeline_create(sky_sh);

	ubo = rd->uniform_buffer_create(sizeof(AtmosphereUBO));

	RD::SamplerState ss;
	ss.mag_filter = RD::SAMPLER_FILTER_LINEAR;
	ss.min_filter = RD::SAMPLER_FILTER_LINEAR;
	ss.mip_filter = RD::SAMPLER_FILTER_LINEAR;
	ss.repeat_u = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	ss.repeat_v = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	ss.repeat_w = RD::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE;
	linear_sampler = rd->sampler_create(ss);

	auto create_lut = [&](int p_w, int p_h) -> RID {
		RD::TextureFormat tf;
		tf.format = RD::DATA_FORMAT_R16G16B16A16_SFLOAT;
		tf.texture_type = RD::TEXTURE_TYPE_2D;
		tf.width = p_w;
		tf.height = p_h;
		tf.depth = 1;
		tf.array_layers = 1;
		tf.mipmaps = 1;
		tf.usage_bits = RD::TEXTURE_USAGE_SAMPLING_BIT | RD::TEXTURE_USAGE_STORAGE_BIT | RD::TEXTURE_USAGE_CAN_COPY_FROM_BIT;
		return rd->texture_create(tf, RD::TextureView());
	};

	transmittance_lut_rd = create_lut(TRANSMITTANCE_WIDTH, TRANSMITTANCE_HEIGHT);
	multiscatter_lut_rd = create_lut(MULTISCATTER_SIZE, MULTISCATTER_SIZE);
	sky_view_lut_rd = create_lut(SKY_LUT_WIDTH, SKY_LUT_HEIGHT);

	// Uniform set for transmittance pass: binding 0 = out image, binding 1 = UBO.
	{
		Vector<RD::Uniform> uniforms;
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u.binding = 0;
			u.append_id(transmittance_lut_rd);
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
			u.binding = 1;
			u.append_id(ubo);
			uniforms.push_back(u);
		}
		transmittance_uniform_set = rd->uniform_set_create(uniforms, trans_sh, 0);
	}

	// Uniform set for multiscatter pass: binding 0 = out image, binding 1 = UBO, binding 2 = transmittance sampler.
	{
		Vector<RD::Uniform> uniforms;
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u.binding = 0;
			u.append_id(multiscatter_lut_rd);
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
			u.binding = 1;
			u.append_id(ubo);
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE;
			u.binding = 2;
			u.append_id(linear_sampler);
			u.append_id(transmittance_lut_rd);
			uniforms.push_back(u);
		}
		multiscatter_uniform_set = rd->uniform_set_create(uniforms, ms_sh, 0);
	}

	// Uniform set for sky-view pass: binding 0 = out image, binding 1 = UBO, binding 2 = transmittance, binding 3 = multiscatter.
	{
		Vector<RD::Uniform> uniforms;
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_IMAGE;
			u.binding = 0;
			u.append_id(sky_view_lut_rd);
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_UNIFORM_BUFFER;
			u.binding = 1;
			u.append_id(ubo);
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE;
			u.binding = 2;
			u.append_id(linear_sampler);
			u.append_id(transmittance_lut_rd);
			uniforms.push_back(u);
		}
		{
			RD::Uniform u;
			u.uniform_type = RD::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE;
			u.binding = 3;
			u.append_id(linear_sampler);
			u.append_id(multiscatter_lut_rd);
			uniforms.push_back(u);
		}
		sky_uniform_set = rd->uniform_set_create(uniforms, sky_sh, 0);
	}

	// Wrap LUTs as RenderingServer textures for direct binding in AtmosphereSkyMaterial.
	TextureStorage *tex_storage = TextureStorage::get_singleton();
	if (tex_storage) {
		transmittance_lut_tex = tex_storage->texture_allocate();
		tex_storage->texture_rd_initialize(transmittance_lut_tex, transmittance_lut_rd);

		sky_view_lut_tex = tex_storage->texture_allocate();
		tex_storage->texture_rd_initialize(sky_view_lut_tex, sky_view_lut_rd);
	}

	composition_dirty = true;
	sky_dirty = true;
	initialized = true;
}

void AtmosphereRD::cleanup() {
	if (!initialized) {
		return;
	}

	TextureStorage *tex_storage = TextureStorage::get_singleton();
	if (tex_storage) {
		if (transmittance_lut_tex.is_valid()) {
			tex_storage->texture_free(transmittance_lut_tex);
			transmittance_lut_tex = RID();
		}
		if (sky_view_lut_tex.is_valid()) {
			tex_storage->texture_free(sky_view_lut_tex);
			sky_view_lut_tex = RID();
		}
	}

	RD *rd = RD::get_singleton();
	if (rd) {
		auto free_if_valid = [&](RID &r_rid) {
			if (r_rid.is_valid()) {
				rd->free_rid(r_rid);
				r_rid = RID();
			}
		};

		free_if_valid(transmittance_uniform_set);
		free_if_valid(multiscatter_uniform_set);
		free_if_valid(sky_uniform_set);

		free_if_valid(transmittance_lut_rd);
		free_if_valid(multiscatter_lut_rd);
		free_if_valid(sky_view_lut_rd);

		free_if_valid(ubo);
		free_if_valid(linear_sampler);

		free_if_valid(transmittance_pipeline);
		free_if_valid(multiscatter_pipeline);
		free_if_valid(sky_pipeline);
	}

	if (transmittance_shader_version.is_valid()) {
		transmittance_shader.version_free(transmittance_shader_version);
		transmittance_shader_version = RID();
	}
	if (multiscatter_shader_version.is_valid()) {
		multiscatter_shader.version_free(multiscatter_shader_version);
		multiscatter_shader_version = RID();
	}
	if (sky_shader_version.is_valid()) {
		sky_shader.version_free(sky_shader_version);
		sky_shader_version = RID();
	}

	initialized = false;
}

void AtmosphereRD::set_parameters(const Dictionary &p_params) {
	active = true;
	Parameters next = params;

	auto read_float = [&](const char *p_key, float &r_val) {
		if (p_params.has(p_key)) {
			r_val = float(p_params[p_key]);
		}
	};
	auto read_color = [&](const char *p_key, Color &r_val) {
		if (p_params.has(p_key)) {
			r_val = Color(p_params[p_key]);
		}
	};

	read_float("earth_radius_km", next.earth_radius_km);
	read_float("atmosphere_thickness_km", next.atmosphere_thickness_km);
	read_float("min_lut_altitude_m", next.min_lut_altitude_m);
	read_float("altitude_scale", next.altitude_scale);

	read_float("rayleigh_scale", next.rayleigh_scale);
	read_color("rayleigh_tint", next.rayleigh_tint);
	read_float("rayleigh_height_scale_km", next.rayleigh_height_scale_km);

	read_float("mie_scale", next.mie_scale);
	read_float("mie_anisotropy", next.mie_anisotropy);
	read_color("mie_tint", next.mie_tint);
	read_float("mie_height_scale_km", next.mie_height_scale_km);

	read_float("ozone_density", next.ozone_density);
	read_float("multi_scatter_factor", next.multi_scatter_factor);
	read_color("ground_albedo", next.ground_albedo);

	read_float("overcast_amount", next.overcast_amount);
	read_float("overcast_min_brightness", next.overcast_min_brightness);

	read_color("twilight_tint", next.twilight_tint);
	read_float("twilight_exposure_boost", next.twilight_exposure_boost);
	read_float("sun_intensity", next.sun_intensity);

	// Composition parameters require rebuilding transmittance + multiscatter LUTs.
	const bool comp_changed =
			!Math::is_equal_approx(next.earth_radius_km, params.earth_radius_km) ||
			!Math::is_equal_approx(next.atmosphere_thickness_km, params.atmosphere_thickness_km) ||
			!Math::is_equal_approx(next.rayleigh_scale, params.rayleigh_scale) ||
			!next.rayleigh_tint.is_equal_approx(params.rayleigh_tint) ||
			!Math::is_equal_approx(next.rayleigh_height_scale_km, params.rayleigh_height_scale_km) ||
			!Math::is_equal_approx(next.mie_scale, params.mie_scale) ||
			!next.mie_tint.is_equal_approx(params.mie_tint) ||
			!Math::is_equal_approx(next.mie_height_scale_km, params.mie_height_scale_km) ||
			!Math::is_equal_approx(next.ozone_density, params.ozone_density) ||
			!next.ground_albedo.is_equal_approx(params.ground_albedo);

	const bool sky_changed =
			comp_changed ||
			!Math::is_equal_approx(next.min_lut_altitude_m, params.min_lut_altitude_m) ||
			!Math::is_equal_approx(next.altitude_scale, params.altitude_scale) ||
			!Math::is_equal_approx(next.mie_anisotropy, params.mie_anisotropy) ||
			!Math::is_equal_approx(next.multi_scatter_factor, params.multi_scatter_factor) ||
			!Math::is_equal_approx(next.overcast_amount, params.overcast_amount) ||
			!Math::is_equal_approx(next.overcast_min_brightness, params.overcast_min_brightness) ||
			!next.twilight_tint.is_equal_approx(params.twilight_tint) ||
			!Math::is_equal_approx(next.twilight_exposure_boost, params.twilight_exposure_boost) ||
			!Math::is_equal_approx(next.sun_intensity, params.sun_intensity);

	params = next;
	if (comp_changed) {
		composition_dirty = true;
	}
	if (sky_changed) {
		sky_dirty = true;
	}
}

void AtmosphereRD::_fill_ubo(AtmosphereUBO &r_ubo, const Vector3 &p_sun_dir, float p_eye_altitude_km, int p_width, int p_height) const {
	r_ubo.earth_radius_km = MAX(params.earth_radius_km, 100.0f);
	r_ubo.atmosphere_thickness_km = MAX(params.atmosphere_thickness_km, 1.0f);
	r_ubo.eye_altitude_km = CLAMP(p_eye_altitude_km, 0.001f, r_ubo.atmosphere_thickness_km - 0.1f);
	r_ubo.multi_scatter_factor = MAX(params.multi_scatter_factor, 0.0f);

	Vector3 sdir = p_sun_dir.length_squared() > 1e-6f ? p_sun_dir.normalized() : Vector3(0.0f, 1.0f, 0.0f);
	r_ubo.sun_direction[0] = sdir.x;
	r_ubo.sun_direction[1] = sdir.y;
	r_ubo.sun_direction[2] = sdir.z;
	r_ubo.mie_anisotropy = CLAMP(params.mie_anisotropy, -0.99f, 0.99f);

	// Hillaire 2020 sea-level RGB Rayleigh scattering coefficients (km^-1).
	Color r_tint = params.rayleigh_tint.srgb_to_linear();
	r_ubo.rayleigh_scattering[0] = 5.802e-3f * params.rayleigh_scale * r_tint.r;
	r_ubo.rayleigh_scattering[1] = 13.558e-3f * params.rayleigh_scale * r_tint.g;
	r_ubo.rayleigh_scattering[2] = 33.100e-3f * params.rayleigh_scale * r_tint.b;
	r_ubo.rayleigh_density_exp_scale = -1.0f / MAX(params.rayleigh_height_scale_km, 0.1f);

	// Hillaire 2020 sea-level Mie scattering & extinction coefficients (km^-1).
	Color m_tint = params.mie_tint.srgb_to_linear();
	r_ubo.mie_scattering[0] = 3.996e-3f * params.mie_scale * m_tint.r;
	r_ubo.mie_scattering[1] = 3.996e-3f * params.mie_scale * m_tint.g;
	r_ubo.mie_scattering[2] = 3.996e-3f * params.mie_scale * m_tint.b;
	r_ubo.mie_density_exp_scale = -1.0f / MAX(params.mie_height_scale_km, 0.05f);

	// Extinction slightly above scattering to preserve Mie single-scattering albedo (~0.908).
	r_ubo.mie_extinction[0] = 4.40e-3f * params.mie_scale;
	r_ubo.mie_extinction[1] = 4.40e-3f * params.mie_scale;
	r_ubo.mie_extinction[2] = 4.40e-3f * params.mie_scale;
	r_ubo.ozone_density = MAX(params.ozone_density, 0.0f);

	// Hillaire 2020 Chappuis ozone absorption (km^-1 at 25 km peak).
	r_ubo.ozone_absorption[0] = 0.650e-3f * r_ubo.ozone_density;
	r_ubo.ozone_absorption[1] = 1.881e-3f * r_ubo.ozone_density;
	r_ubo.ozone_absorption[2] = 0.085e-3f * r_ubo.ozone_density;
	r_ubo.overcast_amount = CLAMP(params.overcast_amount, 0.0f, 1.0f);

	Color ground_lin = params.ground_albedo.srgb_to_linear();
	r_ubo.ground_albedo[0] = ground_lin.r;
	r_ubo.ground_albedo[1] = ground_lin.g;
	r_ubo.ground_albedo[2] = ground_lin.b;
	r_ubo.overcast_brightness = Math::lerp(1.0f, CLAMP(params.overcast_min_brightness, 0.0f, 1.0f), r_ubo.overcast_amount);

	Color tw_tint = params.twilight_tint.srgb_to_linear();
	r_ubo.twilight_tint[0] = tw_tint.r;
	r_ubo.twilight_tint[1] = tw_tint.g;
	r_ubo.twilight_tint[2] = tw_tint.b;
	r_ubo.twilight_exposure_boost = MAX(params.twilight_exposure_boost, 0.0f);

	r_ubo.lut_size[0] = float(p_width);
	r_ubo.lut_size[1] = float(p_height);
	r_ubo.sun_intensity = MAX(params.sun_intensity, 0.0f);
	r_ubo.pad0 = 0.0f;
}

bool AtmosphereRD::update(const Vector3 &p_sun_direction, float p_camera_altitude_m) {
	if (!initialized) {
		return false;
	}

	Vector3 sun_dir = p_sun_direction.length_squared() > 1e-6f ? p_sun_direction.normalized() : Vector3(0.0f, 1.0f, 0.0f);
	float eye_altitude_km = MAX(params.min_lut_altitude_m, p_camera_altitude_m * params.altitude_scale) * 0.001f;

	// Dirty check: skip GPU dispatches when nothing visible has changed.
	constexpr float SUN_EPS = 2.0e-7f; // ~0.036 deg
	constexpr float ALT_EPS_KM = 0.02f; // 20 m
	if (!composition_dirty && !sky_dirty &&
			(1.0f - last_sun_direction.dot(sun_dir)) < SUN_EPS &&
			Math::abs(last_eye_altitude_km - eye_altitude_km) < ALT_EPS_KM) {
		return false;
	}

	RD *rd = RD::get_singleton();
	ERR_FAIL_NULL_V(rd, false);

	rd->draw_command_begin_label("Atmosphere LUTs");

	AtmosphereUBO ubo_data;

	if (composition_dirty) {
		// 1. Transmittance LUT (256x64)
		_fill_ubo(ubo_data, sun_dir, eye_altitude_km, TRANSMITTANCE_WIDTH, TRANSMITTANCE_HEIGHT);
		rd->buffer_update(ubo, 0, sizeof(AtmosphereUBO), &ubo_data);

		RD::ComputeListID cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, transmittance_pipeline);
		rd->compute_list_bind_uniform_set(cl, transmittance_uniform_set, 0);
		rd->compute_list_dispatch(cl, (TRANSMITTANCE_WIDTH + 7) / 8, (TRANSMITTANCE_HEIGHT + 7) / 8, 1);
		rd->compute_list_end();

		// 2. Multiple-Scattering LUT (32x32)
		_fill_ubo(ubo_data, sun_dir, eye_altitude_km, MULTISCATTER_SIZE, MULTISCATTER_SIZE);
		rd->buffer_update(ubo, 0, sizeof(AtmosphereUBO), &ubo_data);

		cl = rd->compute_list_begin();
		rd->compute_list_bind_compute_pipeline(cl, multiscatter_pipeline);
		rd->compute_list_bind_uniform_set(cl, multiscatter_uniform_set, 0);
		rd->compute_list_dispatch(cl, (MULTISCATTER_SIZE + 7) / 8, (MULTISCATTER_SIZE + 7) / 8, 1);
		rd->compute_list_end();

		composition_dirty = false;
	}

	// 3. Sky-View LUT (200x100)
	_fill_ubo(ubo_data, sun_dir, eye_altitude_km, SKY_LUT_WIDTH, SKY_LUT_HEIGHT);
	rd->buffer_update(ubo, 0, sizeof(AtmosphereUBO), &ubo_data);

	RD::ComputeListID cl = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(cl, sky_pipeline);
	rd->compute_list_bind_uniform_set(cl, sky_uniform_set, 0);
	rd->compute_list_dispatch(cl, (SKY_LUT_WIDTH + 7) / 8, (SKY_LUT_HEIGHT + 7) / 8, 1);
	rd->compute_list_end();

	rd->draw_command_end_label();

	last_sun_direction = sun_dir;
	last_eye_altitude_km = eye_altitude_km;
	sky_dirty = false;

	return true;
}
