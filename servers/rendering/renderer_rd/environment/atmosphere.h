/**************************************************************************/
/*  atmosphere.h                                                          */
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

#include "core/math/color.h"
#include "core/math/vector3.h"
#include "core/variant/dictionary.h"
#include "servers/rendering/renderer_rd/shaders/environment/atmosphere_multiscatter_lut.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/atmosphere_sky_lut.glsl.gen.h"
#include "servers/rendering/renderer_rd/shaders/environment/atmosphere_transmittance_lut.glsl.gen.h"
#include "servers/rendering/rendering_device.h"

namespace RendererRD {

class AtmosphereRD {
public:
	static constexpr int TRANSMITTANCE_WIDTH = 256;
	static constexpr int TRANSMITTANCE_HEIGHT = 64;
	static constexpr int MULTISCATTER_SIZE = 32;
	static constexpr int SKY_LUT_WIDTH = 200;
	static constexpr int SKY_LUT_HEIGHT = 100;

	struct Parameters {
		float earth_radius_km = 6371.0f;
		float atmosphere_thickness_km = 100.0f;
		float min_lut_altitude_m = 200.0f;
		float altitude_scale = 1.0f;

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

		float overcast_amount = 0.0f;
		float overcast_min_brightness = 0.45f;

		Color twilight_tint = Color(1.0f, 0.92f, 1.08f, 1.0f);
		float twilight_exposure_boost = 1.0f;
		float sun_intensity = 20.0f;
	};

private:
	static AtmosphereRD *singleton;

	struct AtmosphereUBO {
		float earth_radius_km;
		float atmosphere_thickness_km;
		float eye_altitude_km;
		float multi_scatter_factor;

		float sun_direction[3];
		float mie_anisotropy;

		float rayleigh_scattering[3];
		float rayleigh_density_exp_scale;

		float mie_scattering[3];
		float mie_density_exp_scale;

		float mie_extinction[3];
		float ozone_density;

		float ozone_absorption[3];
		float overcast_amount;

		float ground_albedo[3];
		float overcast_brightness;

		float twilight_tint[3];
		float twilight_exposure_boost;

		float lut_size[2];
		float sun_intensity;
		float pad0;
	};

	AtmosphereTransmittanceLutShaderRD transmittance_shader;
	RID transmittance_shader_version;
	RID transmittance_pipeline;

	AtmosphereMultiscatterLutShaderRD multiscatter_shader;
	RID multiscatter_shader_version;
	RID multiscatter_pipeline;

	AtmosphereSkyLutShaderRD sky_shader;
	RID sky_shader_version;
	RID sky_pipeline;

	RID ubo;
	RID linear_sampler;

	RID transmittance_lut_rd;
	RID multiscatter_lut_rd;
	RID sky_view_lut_rd;

	RID transmittance_uniform_set;
	RID multiscatter_uniform_set;
	RID sky_uniform_set;

	// RenderingServer texture wrappers so SkyMaterials can bind these LUTs directly.
	RID transmittance_lut_tex;
	RID sky_view_lut_tex;

	Parameters params;
	bool initialized = false;
	bool active = false;
	bool composition_dirty = true;
	bool sky_dirty = true;

	Vector3 last_sun_direction = Vector3(2.0f, 2.0f, 2.0f);
	float last_eye_altitude_km = -1.0f;

	void _fill_ubo(AtmosphereUBO &r_ubo, const Vector3 &p_sun_dir, float p_eye_altitude_km, int p_width, int p_height) const;

public:
	static AtmosphereRD *get_singleton() { return singleton; }

	void init();
	void cleanup();

	void set_parameters(const Dictionary &p_params);
	const Parameters &get_parameters() const { return params; }

	// Returns true if the sky-view LUT was re-dispatched this frame (so SkyRD can refresh radiance).
	bool update(const Vector3 &p_sun_direction, float p_camera_altitude_m);

	bool is_initialized() const { return initialized; }
	bool is_active() const { return initialized && active; }

	RID get_sky_view_lut_rd() const { return sky_view_lut_rd; }
	RID get_transmittance_lut_rd() const { return transmittance_lut_rd; }
	RID get_sky_lut_texture() const { return sky_view_lut_tex; }
	RID get_transmittance_lut_texture() const { return transmittance_lut_tex; }

	AtmosphereRD();
	~AtmosphereRD();
};

} // namespace RendererRD
