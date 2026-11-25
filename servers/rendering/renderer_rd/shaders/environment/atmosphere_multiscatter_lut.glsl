#[compute]

#version 450

#VERSION_DEFINES

#include "atmosphere_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 0) uniform restrict writeonly image2D multiscatter_lut_out;
layout(set = 0, binding = 2) uniform sampler2D transmittance_lut;

const int SQRT_SAMPLES = 8;
const int RAY_MARCH_STEPS = 20;

void integrate_direction(vec3 ray_origin, vec3 ray_dir, vec3 sun_dir, out vec3 L, out vec3 f_ms) {
	L = vec3(0.0);
	f_ms = vec3(0.0);

	float r_bot = atmos.earth_radius_km;
	float r_top = r_bot + atmos.atmosphere_thickness_km;

	float atmos_dist = atmos_ray_sphere_intersect(ray_origin, ray_dir, r_top);
	float ground_dist = atmos_ray_sphere_intersect(ray_origin, ray_dir, r_bot);
	bool hit_ground = ground_dist > 0.0;
	float t_max = hit_ground ? ground_dist : atmos_dist;
	if (t_max <= 0.0) {
		return;
	}

	float dt = t_max / float(RAY_MARCH_STEPS);
	vec3 throughput = vec3(1.0);

	for (int i = 0; i < RAY_MARCH_STEPS; ++i) {
		float t = (float(i) + 0.5) * dt;
		vec3 p = ray_origin + ray_dir * t;

		float r = length(p);
		vec3 up = p / r;
		float altitude = r - r_bot;
		float sun_cos_zenith = dot(up, sun_dir);

		vec3 rayleigh_s, mie_s, extinction;
		atmos_sample_medium(altitude, rayleigh_s, mie_s, extinction);
		vec3 scattering = rayleigh_s + mie_s;

		vec3 step_trans = exp(-dt * extinction);
		vec3 inv_ext = 1.0 / max(extinction, vec3(1e-7));

		// Isotropic unit-radiance transfer factor.
		vec3 ms_int = (scattering - scattering * step_trans) * inv_ext;
		f_ms += throughput * ms_int;

		// Earth shadow occlusion is critical for accurate twilight / Blue Hour multiple scattering.
		float earth_shadow = atmos_ray_sphere_intersect(p, sun_dir, r_bot) >= 0.0 ? 0.0 : 1.0;
		vec2 t_uv = atmos_transmittance_uv_from_r_mu(r, sun_cos_zenith);
		vec3 trans_to_sun = textureLod(transmittance_lut, t_uv, 0.0).rgb;

		vec3 S = scattering * ATMOS_INV_4PI * trans_to_sun * earth_shadow;
		vec3 S_int = (S - S * step_trans) * inv_ext;
		L += throughput * S_int;

		throughput *= step_trans;
	}

	if (hit_ground) {
		vec3 p_g = ray_origin + ray_dir * ground_dist;
		float r_g = length(p_g);
		vec3 up_g = p_g / r_g;
		float sun_cos = dot(up_g, sun_dir);
		if (sun_cos > 0.0) {
			vec2 t_uv = atmos_transmittance_uv_from_r_mu(r_g, sun_cos);
			vec3 trans_to_sun = textureLod(transmittance_lut, t_uv, 0.0).rgb;
			L += throughput * trans_to_sun * sun_cos * (atmos.ground_albedo * ATMOS_INV_PI);
		}
	}
}

void main() {
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	ivec2 tex_size = ivec2(atmos.lut_size);
	if (pos.x >= tex_size.x || pos.y >= tex_size.y) {
		return;
	}

	vec2 uv = (vec2(pos) + 0.5) / vec2(tex_size);

	float sun_cos_zenith = uv.x * 2.0 - 1.0;
	float altitude = clamp(uv.y, 0.0, 1.0) * atmos.atmosphere_thickness_km;

	vec3 sun_dir = vec3(sqrt(max(0.0, 1.0 - sun_cos_zenith * sun_cos_zenith)), sun_cos_zenith, 0.0);
	vec3 ray_origin = vec3(0.0, atmos.earth_radius_km + altitude, 0.0);

	vec3 L_total = vec3(0.0);
	vec3 f_ms_total = vec3(0.0);

	for (int i = 0; i < SQRT_SAMPLES; ++i) {
		for (int j = 0; j < SQRT_SAMPLES; ++j) {
			float rand_a = (float(i) + 0.5) / float(SQRT_SAMPLES);
			float rand_b = (float(j) + 0.5) / float(SQRT_SAMPLES);
			float theta = 2.0 * ATMOS_PI * rand_a;
			float phi = acos(1.0 - 2.0 * rand_b);
			float sin_phi = sin(phi);
			vec3 dir = vec3(cos(theta) * sin_phi, cos(phi), sin(theta) * sin_phi);

			vec3 L, f_ms;
			integrate_direction(ray_origin, dir, sun_dir, L, f_ms);
			L_total += L;
			f_ms_total += f_ms;
		}
	}

	float inv_n = 1.0 / float(SQRT_SAMPLES * SQRT_SAMPLES);
	L_total *= inv_n;
	f_ms_total *= inv_n;

	vec3 multiple_scattering = L_total / max(vec3(1.0) - f_ms_total, vec3(1e-4));
	imageStore(multiscatter_lut_out, pos, vec4(multiple_scattering, 1.0));
}
