#[compute]

#version 450

#VERSION_DEFINES

#include "atmosphere_inc.glsl"

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(rgba16f, set = 0, binding = 0) uniform restrict writeonly image2D transmittance_lut_out;

const int TRANSMITTANCE_STEPS = 40;

void main() {
	ivec2 pos = ivec2(gl_GlobalInvocationID.xy);
	ivec2 tex_size = ivec2(atmos.lut_size);
	if (pos.x >= tex_size.x || pos.y >= tex_size.y) {
		return;
	}

	vec2 uv = (vec2(pos) + 0.5) / vec2(tex_size);

	float r;
	float mu;
	atmos_transmittance_r_mu_from_uv(uv, r, mu);

	vec3 ray_origin = vec3(0.0, r, 0.0);
	vec3 ray_dir = vec3(sqrt(max(0.0, 1.0 - mu * mu)), mu, 0.0);

	float r_top = atmos.earth_radius_km + atmos.atmosphere_thickness_km;
	float t_max = atmos_ray_sphere_intersect(ray_origin, ray_dir, r_top);
	if (t_max <= 0.0) {
		imageStore(transmittance_lut_out, pos, vec4(1.0));
		return;
	}

	float dt = t_max / float(TRANSMITTANCE_STEPS);
	vec3 optical_depth = vec3(0.0);

	for (int i = 0; i < TRANSMITTANCE_STEPS; ++i) {
		float t = (float(i) + 0.5) * dt;
		vec3 p = ray_origin + ray_dir * t;
		float altitude = length(p) - atmos.earth_radius_km;

		vec3 rayleigh_s, mie_s, extinction;
		atmos_sample_medium(altitude, rayleigh_s, mie_s, extinction);
		optical_depth += extinction * dt;
	}

	vec3 transmittance = exp(-optical_depth);
	imageStore(transmittance_lut_out, pos, vec4(transmittance, 1.0));
}
