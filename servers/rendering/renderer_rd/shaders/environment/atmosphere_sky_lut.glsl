#[compute]

#version 450

#VERSION_DEFINES

#include "atmosphere_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 0) uniform restrict writeonly image2D sky_view_lut_out;
layout(set = 0, binding = 2) uniform sampler2D transmittance_lut;
layout(set = 0, binding = 3) uniform sampler2D multiscatter_lut;

const int IN_SCATTERING_STEPS = 32;

void main() {
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	ivec2 tex_size = ivec2(atmos.lut_size);
	if (pos.x >= tex_size.x || pos.y >= tex_size.y) {
		return;
	}

	vec2 uv = (vec2(pos) + 0.5) / vec2(tex_size);

	// Azimuth in [-pi, pi] matching atan(dir.z, dir.x) in sky shader.
	float azimuth = (uv.x * 2.0 - 1.0) * ATMOS_PI;

	// Non-linear elevation mapping: higher texel density near horizon (where twilight & Blue Hour live).
	float v_signed = uv.y * 2.0 - 1.0;
	float elev = v_signed * v_signed * sign(v_signed) * (ATMOS_PI * 0.5);

	float cos_elev = cos(elev);
	// World-space +Y up ray direction.
	vec3 ray_dir = vec3(cos_elev * cos(azimuth), sin(elev), cos_elev * sin(azimuth));

	float r_bot = atmos.earth_radius_km;
	float r_top = r_bot + atmos.atmosphere_thickness_km;
	float eye_alt = max(0.001, atmos.eye_altitude_km);
	vec3 ray_origin = vec3(0.0, r_bot + eye_alt, 0.0);

	float atmos_dist = atmos_ray_sphere_intersect(ray_origin, ray_dir, r_top);
	float ground_dist = atmos_ray_sphere_intersect(ray_origin, ray_dir, r_bot);
	float t_max = (ground_dist > 0.0) ? ground_dist : atmos_dist;
	if (t_max <= 0.0) {
		imageStore(sky_view_lut_out, pos, vec4(0.0, 0.0, 0.0, 1.0));
		return;
	}

	vec3 sun_dir = normalize(atmos.sun_direction);
	float cos_theta = dot(ray_dir, sun_dir);
	float rayleigh_phase = atmos_rayleigh_phase(cos_theta);
	float mie_phase = atmos_mie_phase(cos_theta, atmos.mie_anisotropy);

	float dt = t_max / float(IN_SCATTERING_STEPS);
	vec3 L_inscatter = vec3(0.0);
	vec3 throughput = vec3(1.0);

	for (int i = 0; i < IN_SCATTERING_STEPS; ++i) {
		float t = (float(i) + 0.5) * dt;
		vec3 p = ray_origin + ray_dir * t;

		float r = length(p);
		vec3 up = p / r;
		float altitude = r - r_bot;
		float norm_alt = clamp(altitude / atmos.atmosphere_thickness_km, 0.0, 1.0);
		float sun_cos_zenith = dot(up, sun_dir);

		vec3 rayleigh_s, mie_s, extinction;
		atmos_sample_medium(altitude, rayleigh_s, mie_s, extinction);

		// Earth shadow occlusion: cuts off direct lower-troposphere sunlight at sunset while
		// upper stratospheric ozone & multiple scattering continue illuminating the sky -> true Blue Hour!
		float earth_shadow = atmos_ray_sphere_intersect(p, sun_dir, r_bot) >= 0.0 ? 0.0 : 1.0;

		vec2 t_uv = atmos_transmittance_uv_from_r_mu(r, sun_cos_zenith);
		vec3 trans_to_sun = textureLod(transmittance_lut, t_uv, 0.0).rgb * earth_shadow;

		vec2 ms_uv = vec2(clamp(sun_cos_zenith * 0.5 + 0.5, 0.0, 1.0), norm_alt);
		vec3 ms = textureLod(multiscatter_lut, ms_uv, 0.0).rgb * atmos.multi_scatter_factor;

		vec3 S = atmos.sun_intensity * (rayleigh_s * (rayleigh_phase * trans_to_sun + ms) + mie_s * (mie_phase * trans_to_sun + ms));

		vec3 step_trans = exp(-dt * extinction);
		vec3 S_int = (S - S * step_trans) / max(extinction, vec3(1e-7));
		L_inscatter += throughput * S_int;
		throughput *= step_trans;
	}

	// Blue Hour / Twilight exposure & artistic tint control.
	// Peaks smoothly when sun is near/just below the horizon (+5 deg to -12 deg),
	// then fades cleanly back to 1.0 as night falls so deep night stays dark.
	float sun_y = sun_dir.y;
	float twilight_weight = smoothstep(-0.22, -0.04, sun_y) * (1.0 - smoothstep(0.02, 0.16, sun_y));
	if (twilight_weight > 0.0001) {
		float boost = mix(1.0, 1.0 + atmos.twilight_exposure_boost * 6.0, twilight_weight);
		vec3 tint = mix(vec3(1.0), atmos.twilight_tint, twilight_weight);
		L_inscatter *= boost * tint;
	}

	// Overcast desaturation & dimming baked into the LUT so sky, clouds, and aerial haze stay unified.
	if (atmos.overcast_amount > 0.0001) {
		float luma = dot(L_inscatter, vec3(0.2126, 0.7152, 0.0722));
		L_inscatter = mix(L_inscatter, vec3(luma), clamp(atmos.overcast_amount, 0.0, 1.0));
		L_inscatter *= atmos.overcast_brightness;
	}

	imageStore(sky_view_lut_out, pos, vec4(max(L_inscatter, vec3(0.0)), 1.0));
}
