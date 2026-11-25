// Shared Hillaire 2020 physically-based sky atmosphere constants, UBO, and helpers.
// Used by atmosphere_transmittance_lut.glsl, atmosphere_multiscatter_lut.glsl,
// and atmosphere_sky_lut.glsl so all three LUTs stay 100% consistent.

const float ATMOS_PI = 3.14159265358979323846;
const float ATMOS_INV_PI = 0.31830988618379067154;
const float ATMOS_INV_4PI = 0.25 * ATMOS_INV_PI;
const float ATMOS_RAYLEIGH_PHASE_SCALE = (3.0 / 16.0) * ATMOS_INV_PI;

layout(set = 0, binding = 1, std140) uniform AtmosphereParams {
	float earth_radius_km;
	float atmosphere_thickness_km;
	float eye_altitude_km;
	float multi_scatter_factor;

	vec3 sun_direction; // World-space (+Y up), pointing toward sun.
	float mie_anisotropy;

	vec3 rayleigh_scattering; // km^-1 at sea level (RGB)
	float rayleigh_density_exp_scale; // -1.0 / H_R

	vec3 mie_scattering; // km^-1 at sea level (RGB)
	float mie_density_exp_scale; // -1.0 / H_M

	vec3 mie_extinction; // km^-1 at sea level (RGB)
	float ozone_density;

	vec3 ozone_absorption; // km^-1 at 25 km peak (RGB)
	float overcast_amount;

	vec3 ground_albedo;
	float overcast_brightness;

	vec3 twilight_tint;
	float twilight_exposure_boost;

	vec2 lut_size;
	float sun_intensity;
	float pad0;
}
atmos;

// Returns distance to first intersection with sphere centered at origin, or -1.0 if none.
float atmos_ray_sphere_intersect(vec3 ro, vec3 rd, float radius) {
	float b = dot(ro, rd);
	float c = dot(ro, ro) - radius * radius;
	if (c > 0.0 && b > 0.0) {
		return -1.0;
	}
	float disc = b * b - c;
	if (disc < 0.0) {
		return -1.0;
	}
	float s = sqrt(disc);
	if (disc > b * b) {
		return -b + s;
	}
	return -b - s;
}

float atmos_rayleigh_phase(float cos_theta) {
	return ATMOS_RAYLEIGH_PHASE_SCALE * (1.0 + cos_theta * cos_theta);
}

float atmos_mie_phase(float cos_theta, float g) {
	float gg = g * g;
	float denom = max(1.0 + gg - 2.0 * g * cos_theta, 1e-4);
	return ATMOS_INV_4PI * (1.0 - gg) / (denom * sqrt(denom));
}

void atmos_sample_medium(float altitude_km, out vec3 rayleigh_s, out vec3 mie_s, out vec3 extinction) {
	float h = max(altitude_km, 0.0);
	float rayleigh_density = exp(h * atmos.rayleigh_density_exp_scale);
	float mie_density = exp(h * atmos.mie_density_exp_scale);
	// Tent ozone distribution centered at 25 km with 15 km half-width (Hillaire 2020).
	float ozone_weight = max(0.0, 1.0 - abs(h - 25.0) / 15.0);

	rayleigh_s = atmos.rayleigh_scattering * rayleigh_density;
	mie_s = atmos.mie_scattering * mie_density;
	vec3 mie_ext = atmos.mie_extinction * mie_density;
	vec3 ozone_ext = atmos.ozone_absorption * ozone_weight;

	extinction = rayleigh_s + mie_ext + ozone_ext;
}

// Bruneton / Hillaire 2020 non-linear transmittance LUT parameterization.
// Concentrates texel precision around the horizon where sunset/Blue Hour paths occur.
vec2 atmos_transmittance_uv_from_r_mu(float r, float mu) {
	float r_bot = atmos.earth_radius_km;
	float r_top = r_bot + atmos.atmosphere_thickness_km;
	float H = sqrt(max(0.0, r_top * r_top - r_bot * r_bot));
	float rho = sqrt(max(0.0, r * r - r_bot * r_bot));

	float disc = r * r * (mu * mu - 1.0) + r_top * r_top;
	float d = max(0.0, -r * mu + sqrt(max(0.0, disc)));

	float d_min = r_top - r;
	float d_max = rho + H;
	float x_mu = (d - d_min) / max(d_max - d_min, 1e-5);
	float x_r = rho / max(H, 1e-5);

	return clamp(vec2(x_mu, x_r), vec2(0.0), vec2(1.0));
}

void atmos_transmittance_r_mu_from_uv(vec2 uv, out float r, out float mu) {
	float r_bot = atmos.earth_radius_km;
	float r_top = r_bot + atmos.atmosphere_thickness_km;
	float H = sqrt(max(0.0, r_top * r_top - r_bot * r_bot));
	float rho = H * uv.y;
	r = sqrt(rho * rho + r_bot * r_bot);

	float d_min = r_top - r;
	float d_max = rho + H;
	float d = d_min + uv.x * (d_max - d_min);
	mu = (d <= 1e-5) ? 1.0 : (H * H - rho * rho - d * d) / (2.0 * r * d);
	mu = clamp(mu, -1.0, 1.0);
}
