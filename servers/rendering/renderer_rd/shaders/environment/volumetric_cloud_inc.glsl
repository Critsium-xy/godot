// Shared VolumetricCloud UBO, coordinate helpers, Nubis density evaluation,
// and energy-conserving Beer-Lambert + multi-scattering raymarching.

const float VC_PI = 3.14159265358979323846;
const float VC_INV_4PI = 0.25 / VC_PI;

layout(set = 0, binding = 0, std140) uniform VolumetricCloudParams {
	mat4 inv_projection;
	mat4 cam_transform; // camera-to-world (inv_view)
	mat4 prev_view_proj; // world-to-prev-clip (prev_proj * prev_view)

	vec3 cam_pos;
	float time;

	vec3 sun_direction; // world-space pointing toward sun
	float sun_energy;

	vec3 sun_color; // linear RGB
	float coverage;

	vec3 ambient_color; // linear RGB fallback
	float ambient_sky_affect;

	float density;
	float cloud_floor;
	float cloud_ceiling;
	float cloud_scale;

	float vertical_noise_detail;
	float detail_erosion;
	float detail_inversion_height;
	float coverage_density_influence;

	float curl_strength;
	float cloud_type_influence;
	float cloud_type_scale;
	float cloud_type_bias;

	float cloud_type_contrast;
	float light_absorption;
	float powder_strength;
	float anisotropy;

	float back_anisotropy;
	int multi_scatter_octaves;
	float aerial_perspective_distance;
	float temporal_blend;

	vec2 wind_offset; // accumulated world XZ wind offset (meters)
	vec2 detail_wind_offset;

	ivec2 render_size; // low-res size (raymarch / temporal)
	ivec2 full_size; // viewport internal size (composite)

	int max_steps;
	int light_steps;
	uint frame_index;
	float spatial_denoise_strength;

	float sky_lut_active; // > 0.5 when AtmosphereRD sky-view LUT is active
	float sky_baked_blend; // cross-fade [0..1] for Sky-Baked mode
	ivec2 tile_offset; // pixel offset for Sky-Baked tiled update

	ivec2 tile_size;
	ivec2 sky_baked_size;

	float history_valid; // 0.0 on first frame / resize / reset, 1.0 otherwise
	float z_near;
	float z_far;
	float earth_radius_m; // 6371000.0

	float sharpness;
	float weather_map_as_mask;
	float weather_map_world_size;
	float ambient_occlusion_strength;

	float silver_lining_intensity;
	float has_height_profile_1;
	float has_height_profile_2;
	float _pad_hp;

	vec3 secondary_light_dir;
	float secondary_light_energy;

	vec3 secondary_light_color;
	int point_light_count;

	float atmos_earth_radius_km;
	float atmos_thickness_km;
	float transmittance_lut_active;
	uint rt_shadow_flags;

	vec4 point_light_pos_range[16]; // xyz = world pos, w = range
	vec4 point_light_color_energy[16]; // rgb = linear color * energy, w = attenuation

	float volumetric_fog_enabled;
	float volumetric_fog_inv_length;
	float volumetric_fog_inv_detail_spread;
	float volumetric_fog_sky_affect;

	vec4 shadow_map_bounds; // xy = center_xz, z = inv_size (0 = unavailable), w = shadow_strength
	float god_rays_intensity;
	float god_rays_density;
	float god_rays_max_distance;
	float god_rays_threshold;

	float god_rays_shadow_darkening;
	int cloud_volume_count;
	float sky_cloud_active;
	uint directional_light_count;

	mat4 inv_cam_transform; // world-to-view (cam_transform.affine_inverse())

	uvec4 local_light_counts; // x = omni (<=16), y = spot (<=8), z = area (<=8), w = shadow_flags (bit0 = shadow_atlas_valid, bit1 = receive_shadows)
	uvec4 local_omni_indices[4];
	uvec4 local_spot_indices[2];
	uvec4 local_area_indices[2];
}
vc;

struct CloudVolumeGPU {
	vec4 inv_xform_row0; // world-to-local row 0 (xyz = basis row 0, w = tx)
	vec4 inv_xform_row1; // world-to-local row 1 (xyz = basis row 1, w = ty)
	vec4 inv_xform_row2; // world-to-local row 2 (xyz = basis row 2, w = tz)
	vec4 half_size_shape; // xyz = half_size, w = shape (0=BOX, 1=ELLIPSOID, 2=CYLINDER)
	vec4 density_cov_fade_blend; // x = density, y = coverage, z = edge_fade, w = blend_mode (0=ADD, 1=SUBTRACT)
	vec4 albedo_scale; // rgb = linear albedo, w = noise_scale
	vec4 wind_detail_shadow; // xy = wind_offset, z = detail_erosion, w = shadow_strength (0 = no shadow)
	vec4 shadow_optical; // x = shadow_softness, y = absorption, z = anisotropy, w = emission_threshold
	vec4 emission_rgb_energy; // rgb = linear emission * energy, w = emission_energy
	vec4 custom_params; // x = material_slot (-1 = procedural, 0..7 = baked FogMaterial), y = receive_shadow (0/1), zw = reserved
};

vec3 vc_vol_to_local_pos(CloudVolumeGPU v, vec3 p) {
	return vec3(
			dot(v.inv_xform_row0.xyz, p) + v.inv_xform_row0.w,
			dot(v.inv_xform_row1.xyz, p) + v.inv_xform_row1.w,
			dot(v.inv_xform_row2.xyz, p) + v.inv_xform_row2.w);
}

vec3 vc_vol_to_local_dir(CloudVolumeGPU v, vec3 d) {
	return vec3(
			dot(v.inv_xform_row0.xyz, d),
			dot(v.inv_xform_row1.xyz, d),
			dot(v.inv_xform_row2.xyz, d));
}

bool vc_vol_intersect_box(vec3 local_ro, vec3 local_rd, vec3 half_size, out float t0, out float t1) {
	vec3 inv_d = 1.0 / mix(local_rd, vec3(1e-6), lessThan(abs(local_rd), vec3(1e-6)));
	vec3 t_a = (-half_size - local_ro) * inv_d;
	vec3 t_b = (half_size - local_ro) * inv_d;
	vec3 t_min = min(t_a, t_b);
	vec3 t_max = max(t_a, t_b);
	t0 = max(t_min.x, max(t_min.y, t_min.z));
	t1 = min(t_max.x, min(t_max.y, t_max.z));
	return t1 > t0;
}

float vc_vol_shape_weight(vec3 local_p, vec3 half_size, float shape, float edge_fade) {
	vec3 q = local_p / max(half_size, vec3(0.05));
	float inside;
	if (shape < 0.5) {
		// BOX
		vec3 d = 1.0 - abs(q);
		inside = min(d.x, min(d.y, d.z));
	} else if (shape < 1.5) {
		// ELLIPSOID
		inside = 1.0 - length(q);
	} else {
		// CYLINDER
		inside = min(1.0 - length(q.xz), 1.0 - abs(q.y));
	}
	return smoothstep(0.0, max(edge_fade, 0.01), inside);
}

float vc_remap(float v, float lo1, float hi1, float lo2, float hi2) {
	return lo2 + (v - lo1) * (hi2 - lo2) / max(hi1 - lo1, 1e-6);
}

// Matches Godot Forward+ / VolumetricFog get_omni_attenuation exactly.
float vc_omni_attenuation(float dist, float inv_range, float decay) {
	float nd = dist * inv_range;
	nd *= nd;
	nd *= nd; // nd^4
	nd = max(1.0 - nd, 0.0);
	nd *= nd; // nd^2
	return nd * pow(max(dist, 0.05), -max(decay, 0.0));
}

// Interleaved Gradient Noise + Golden Ratio low-discrepancy temporal sequence.
float vc_temporal_jitter(ivec2 pixel, uint frame) {
	float ign = fract(52.9829189 * fract(dot(vec2(pixel), vec2(0.06711056, 0.00583715))));
	return fract(ign + float(frame & 1023u) * 0.61803398875);
}

// Octahedral hemisphere-focused encoding (upper hemisphere + slight horizon margin) for Sky-Baked clouds.
vec2 vc_dir_to_oct(vec3 d) {
	d /= (abs(d.x) + abs(d.y) + abs(d.z));
	vec2 o = d.z >= 0.0 ? d.xy : (1.0 - abs(d.yx)) * vec2(d.x >= 0.0 ? 1.0 : -1.0, d.y >= 0.0 ? 1.0 : -1.0);
	return o * 0.5 + 0.5;
}

vec3 vc_oct_to_dir(vec2 uv) {
	vec2 f = uv * 2.0 - 1.0;
	vec3 n = vec3(f.x, f.y, 1.0 - abs(f.x) - abs(f.y));
	float t = max(-n.z, 0.0);
	n.x += n.x >= 0.0 ? -t : t;
	n.y += n.y >= 0.0 ? -t : t;
	return normalize(n);
}

vec3 vc_sample_sky_lut(sampler2D sky_lut, vec3 dir) {
	float phi = atan(dir.z, dir.x);
	float theta = asin(clamp(dir.y, -1.0, 1.0));
	vec2 uv;
	uv.x = phi / (2.0 * VC_PI) + 0.5;
	uv.y = sqrt(abs(theta) / (VC_PI * 0.5)) * sign(theta) * 0.5 + 0.5;
	return textureLod(sky_lut, uv, 0.0).rgb;
}

// Physical Hillaire 2020 transmittance LUT lookup at cloud altitude for automatic sunrise/sunset color shift.
vec3 vc_sample_transmittance(sampler2D trans_lut, float altitude_m, float mu) {
	if (vc.transmittance_lut_active < 0.5) {
		return vec3(1.0);
	}
	float r_bot = vc.atmos_earth_radius_km;
	float r_top = r_bot + vc.atmos_thickness_km;
	float r = r_bot + max(altitude_m * 0.001, 0.2);
	float H = sqrt(max(0.0, r_top * r_top - r_bot * r_bot));
	float rho = sqrt(max(0.0, r * r - r_bot * r_bot));
	float disc = r * r * (mu * mu - 1.0) + r_top * r_top;
	float d = max(0.0, -r * mu + sqrt(max(0.0, disc)));
	float d_min = r_top - r;
	float d_max = rho + H;
	vec2 uv = clamp(vec2((d - d_min) / max(d_max - d_min, 1e-5), rho / max(H, 1e-5)), vec2(0.0), vec2(1.0));
	// Slight boost (1.05) keeps high-noon clouds crisp white while low sun/moon angles shift golden -> crimson.
	return textureLod(trans_lut, uv, 0.0).rgb * 1.05;
}

// Ray-sphere intersection for planetary cloud shell centered at (0, -earth_radius_m, 0).
vec2 vc_ray_sphere_shell(vec3 ro, vec3 rd, float radius) {
	vec3 oc = ro - vec3(0.0, -vc.earth_radius_m, 0.0);
	float b = dot(oc, rd);
	float c = dot(oc, oc) - radius * radius;
	float disc = b * b - c;
	if (disc < 0.0) {
		return vec2(-1.0);
	}
	float s = sqrt(disc);
	return vec2(-b - s, -b + s);
}

bool vc_intersect_cloud_layer(vec3 ro, vec3 rd, float max_dist, out float t_start, out float t_end) {
	float r_bot = vc.earth_radius_m + vc.cloud_floor;
	float r_top = vc.earth_radius_m + vc.cloud_ceiling;
	float alt = length(ro - vec3(0.0, -vc.earth_radius_m, 0.0)) - vc.earth_radius_m;

	vec2 hit_bot = vc_ray_sphere_shell(ro, rd, r_bot);
	vec2 hit_top = vc_ray_sphere_shell(ro, rd, r_top);

	if (alt < vc.cloud_floor) {
		// Below cloud layer.
		if (hit_bot.y < 0.0 || hit_top.y < 0.0) {
			return false;
		}
		t_start = max(hit_bot.y, 0.0);
		t_end = hit_top.y;
	} else if (alt > vc.cloud_ceiling) {
		// Above cloud layer.
		if (hit_top.y < 0.0) {
			return false;
		}
		t_start = max(hit_top.x, 0.0);
		t_end = (hit_bot.x > 0.0) ? hit_bot.x : hit_top.y;
	} else {
		// Inside cloud layer.
		t_start = 0.0;
		t_end = (hit_bot.x > 0.0) ? min(hit_bot.x, hit_top.y) : hit_top.y;
	}

	// Clamp to reasonable horizon march distance and scene depth.
	float max_march = min(max_dist, 120000.0 * max(vc.cloud_scale, 0.1));
	t_end = min(t_end, max_march);
	return t_end > t_start + 1.0;
}

float vc_hg_phase(float cos_theta, float g) {
	float gg = g * g;
	float denom = max(1.0 + gg - 2.0 * g * cos_theta, 1e-4);
	return VC_INV_4PI * (1.0 - gg) / (denom * sqrt(denom));
}

float vc_dual_lobe_phase(float cos_theta) {
	float fwd = vc_hg_phase(cos_theta, vc.anisotropy);
	float bwd = vc_hg_phase(cos_theta, vc.back_anisotropy);
	return mix(bwd, fwd, 0.72);
}

// Vertical height density profile (custom CurveTexture/GradientTexture1D or analytical Nubis cumulus/stratus).
float vc_height_gradient(float h, float cloud_type, sampler2D hp1_tex, sampler2D hp2_tex) {
	float hc = clamp(h, 0.0, 1.0);
	float p1 = (vc.has_height_profile_1 > 0.5)
			? textureLod(hp1_tex, vec2(hc, 0.5), 0.0).r
			: (smoothstep(0.0, 0.10, hc) * smoothstep(1.0, 0.52, hc));
	float p2 = (vc.has_height_profile_2 > 0.5)
			? textureLod(hp2_tex, vec2(hc, 0.5), 0.0).r
			: (smoothstep(0.0, 0.08, hc) * smoothstep(0.55, 0.18, hc));
	return mix(p1, p2, clamp(cloud_type * vc.cloud_type_influence, 0.0, 1.0));
}

float vc_sample_density(
		vec3 world_pos,
		bool high_detail,
		sampler2D weather_tex,
		sampler3D shape_tex,
		sampler3D detail_tex,
		sampler2D hp1_tex,
		sampler2D hp2_tex) {
	float thickness = max(vc.cloud_ceiling - vc.cloud_floor, 10.0);
	float alt = length(world_pos - vec3(0.0, -vc.earth_radius_m, 0.0)) - vc.earth_radius_m;
	float h = (alt - vc.cloud_floor) / thickness;
	if (h <= 0.0 || h >= 1.0) {
		return 0.0;
	}

	float scale = max(vc.cloud_scale, 0.005);
	float weather_scale = 34000.0 * scale;
	float shape_scale = 5800.0 * scale;
	float detail_scale = 1050.0 * scale;

	vec2 wind_xz = world_pos.xz - vc.wind_offset;
	vec4 weather;
	float local_cov;
	if (vc.weather_map_as_mask > 0.5) {
		vec2 mask_uv = (wind_xz / max(vc.weather_map_world_size, 100.0)) + 0.5;
		vec2 edge = smoothstep(vec2(0.0), vec2(0.04), mask_uv) * smoothstep(vec2(1.0), vec2(0.96), mask_uv);
		float mask_bounds = edge.x * edge.y;
		weather = textureLod(weather_tex, clamp(mask_uv, 0.0, 1.0), 0.0);
		local_cov = clamp(vc.coverage * weather.r * mask_bounds * 1.45, 0.0, 1.0);
	} else {
		vec2 weather_uv = wind_xz / weather_scale;
		weather = textureLod(weather_tex, weather_uv, 0.0);
		local_cov = clamp(mix(vc.coverage, vc.coverage * (0.35 + 1.05 * weather.r), 0.80), 0.0, 1.0);
	}

	if (local_cov <= 0.001) {
		return 0.0;
	}

	// Cloud type from decorrelated swapped-axis weather lookup.
	float cloud_type = 0.0;
	if (vc.cloud_type_influence > 0.001) {
		vec2 type_uv = wind_xz.yx / max(weather_scale * vc.cloud_type_scale, 100.0);
		float raw_type = textureLod(weather_tex, type_uv, 0.0).g;
		cloud_type = clamp((raw_type - 0.5) * vc.cloud_type_contrast + 0.5 + vc.cloud_type_bias, 0.0, 1.0);
	}

	float height_grad = vc_height_gradient(h, cloud_type, hp1_tex, hp2_tex);
	if (height_grad <= 0.001) {
		return 0.0;
	}

	// Base 3D Perlin-Worley shape with 3D vector curl billowing displacement.
	vec3 shape_pos = vec3(wind_xz.x, (alt - vc.cloud_floor) * vc.vertical_noise_detail, wind_xz.y) / shape_scale;
	if (vc.curl_strength > 0.001) {
		vec3 curl_v = textureLod(detail_tex, shape_pos * 1.35, 0.0).rgb * 2.0 - 1.0;
		shape_pos += curl_v * (vc.curl_strength * 0.08 * (0.3 + 0.7 * h));
	}
	vec4 shape_s = textureLod(shape_tex, shape_pos, 0.0);
	float low_freq_fbm = shape_s.g * 0.625 + shape_s.b * 0.25 + shape_s.a * 0.125;
	float base_cloud = vc_remap(shape_s.r, -(1.0 - low_freq_fbm), 1.0, 0.0, 1.0);
	base_cloud *= height_grad;

	// Weather coverage modulation + Nubis coverage-density coupling.
	float cloud_with_cov = clamp(vc_remap(base_cloud, 1.0 - local_cov, 1.0, 0.0, 1.0), 0.0, 1.0);
	cloud_with_cov *= mix(1.0, local_cov, vc.coverage_density_influence);

	if (cloud_with_cov <= 0.001) {
		return 0.0;
	}

	if (high_detail && vc.detail_erosion > 0.001) {
		vec3 det_pos = vec3(world_pos.x - vc.detail_wind_offset.x, (alt - vc.cloud_floor) * vc.vertical_noise_detail, world_pos.z - vc.detail_wind_offset.y) / detail_scale;
		if (vc.curl_strength > 0.001) {
			vec3 curl_v = textureLod(detail_tex, det_pos * 0.45, 0.0).rgb * 2.0 - 1.0;
			det_pos += curl_v * (vc.curl_strength * 0.28 * (1.0 - 0.45 * h));
		}
		vec3 det_s = textureLod(detail_tex, det_pos, 0.0).rgb;
		float det_fbm = det_s.r * 0.625 + det_s.g * 0.25 + det_s.b * 0.125;
		// Nubis height transition: wispy cloud bases, billowy cauliflower tops.
		float billow_blend = clamp(h * max(vc.detail_inversion_height, 0.001), 0.0, 1.0);
		float detail_mod = mix(det_fbm, 1.0 - det_fbm, billow_blend);
		float erosion = detail_mod * vc.detail_erosion * mix(0.32, 0.88, 1.0 - cloud_with_cov);
		cloud_with_cov = clamp(vc_remap(cloud_with_cov, erosion, 1.0, 0.0, 1.0), 0.0, 1.0);
	}

	// Crisp cumulus sharpness shaping (smoothstep toward solid cauliflower cores).
	if (vc.sharpness > 0.001 && cloud_with_cov > 0.0) {
		float sharp_edge = max(1.0 - vc.sharpness * 0.82, 0.08);
		float sharp_val = smoothstep(0.0, sharp_edge, cloud_with_cov);
		cloud_with_cov = mix(cloud_with_cov, sharp_val, vc.sharpness * 0.85);
	}

	return cloud_with_cov * vc.density;
}

// Energy-conserving light march with cone sampling, macro inter-cloud shadow, directional Beer-Powder,
// physical atmosphere transmittance, secondary directional light (Sun/Moon), and OmniLight3D scattering.
vec3 vc_evaluate_lighting(
		vec3 pos,
		vec3 rd,
		float cos_theta,
		float local_density,
		float height_frac,
		vec3 sky_ambient,
		vec3 sun_transmittance,
		vec3 sec_transmittance,
		sampler2D weather_tex,
		sampler3D shape_tex,
		sampler3D detail_tex,
		sampler2D hp1_tex,
		sampler2D hp2_tex) {
	float thickness = max(vc.cloud_ceiling - vc.cloud_floor, 10.0);
	float light_dist = thickness * 0.85;
	int lsteps = clamp(vc.light_steps, 2, 16);

	// Orthonormal basis around primary light direction for Nubis cone sampling.
	vec3 up_ref = abs(vc.sun_direction.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
	vec3 l_right = normalize(cross(up_ref, vc.sun_direction));
	vec3 l_up = cross(vc.sun_direction, l_right);

	float optical_depth = 0.0;
	float prev_t = 0.0;
	for (int i = 0; i < lsteps; ++i) {
		// Exponential step spacing + golden-angle cone offset for soft volumetric self-shadowing.
		float frac = float(i + 1) / float(lsteps);
		float t = light_dist * frac * frac;
		float ds = t - prev_t;
		prev_t = t;

		float angle = float(i) * 2.39996323;
		vec3 cone_off = (l_right * cos(angle) + l_up * sin(angle)) * (t * 0.16);
		vec3 lpos = pos + vc.sun_direction * t + cone_off;
		float ld = vc_sample_density(lpos, i < 2, weather_tex, shape_tex, detail_tex, hp1_tex, hp2_tex);
		optical_depth += ld * ds;
	}

	// Distant macro shadow sample: captures tall neighboring cumulus towers casting shadows across gaps.
	{
		float far_t = thickness * 1.75;
		vec3 far_pos = pos + vc.sun_direction * far_t;
		float far_d = vc_sample_density(far_pos, false, weather_tex, shape_tex, detail_tex, hp1_tex, hp2_tex);
		optical_depth += far_d * (thickness * 0.55);
	}

	// Scale-invariant absorption normalized to standard 3 km cloud thickness.
	float sigma_t = vc.light_absorption * (3000.0 / thickness) * 0.014;
	float od = optical_depth * sigma_t;

	// View-directional Beer-Powder sugar effect: strongest on front-lit billows (cos_theta < 0),
	// fades cleanly toward 1.0 when backlit (cos_theta > 0) so silver-lining edges stay luminous.
	float powder_raw = 1.0 - vc.powder_strength * exp(-local_density * thickness * 0.005);
	float powder = mix(1.0, powder_raw, smoothstep(0.55, -0.45, cos_theta));

	// Multi-scattering octave approximation (Wrenninge / Hillaire):
	// sums diminishing optical depth & eccentricity octaves so cloud undersides stay luminous.
	vec3 direct_scatter = vec3(0.0);
	float atten_a = 1.0;
	float contrib_b = 1.0;
	float ecc_c = 1.0;
	int octaves = clamp(vc.multi_scatter_octaves, 1, 4);
	for (int oct = 0; oct < octaves; ++oct) {
		float phase = mix(VC_INV_4PI, vc_dual_lobe_phase(cos_theta), ecc_c);
		direct_scatter += contrib_b * exp(-od * atten_a) * phase;
		atten_a *= 0.45;
		contrib_b *= 0.5;
		ecc_c *= 0.5;
	}

	// Firefly-free backlit silver lining on thin cloud edges facing the sun/moon.
	if (vc.silver_lining_intensity > 0.001 && cos_theta > 0.0) {
		float silver_phase = min(vc_hg_phase(cos_theta, clamp(vc.anisotropy + 0.18, 0.0, 0.90)), 1.25);
		float edge_mask = exp(-od * 0.55) * (1.0 - exp(-local_density * 8.0));
		direct_scatter += vec3(vc.silver_lining_intensity * silver_phase * edge_mask * 0.65);
	}

	float sun_up = smoothstep(-0.08, 0.12, vc.sun_direction.y);
	vec3 sun_lit = vc.sun_color * sun_transmittance * vc.sun_energy * sun_up * direct_scatter * powder * 4.5;

	// Optional secondary directional light (e.g. Sun + Moon cross-fade at twilight/dawn).
	if (vc.secondary_light_energy > 0.001) {
		float sec_up = smoothstep(-0.08, 0.12, vc.secondary_light_dir.y);
		if (sec_up > 0.001) {
			float sec_step = thickness * 0.28;
			float sec_d = vc_sample_density(pos + vc.secondary_light_dir * sec_step, false, weather_tex, shape_tex, detail_tex, hp1_tex, hp2_tex);
			float sec_od = sec_d * sec_step * sigma_t;
			float sec_cos = dot(rd, vc.secondary_light_dir);
			float sec_phase = vc_dual_lobe_phase(sec_cos);
			float sec_scatter = (exp(-sec_od) * sec_phase + 0.5 * exp(-sec_od * 0.45) * mix(VC_INV_4PI, sec_phase, 0.5));
			sun_lit += vc.secondary_light_color * sec_transmittance * vc.secondary_light_energy * sec_up * sec_scatter * 4.5;
		}
	}

	// Optional cloud-overlapping OmniLight3D point lights (lightning, explosions, beacons, aircraft).
	vec3 point_lit = vec3(0.0);
	int pcount = min(vc.point_light_count, 16);
	for (int p = 0; p < pcount; ++p) {
		vec4 pr = vc.point_light_pos_range[p];
		vec3 to_light = pr.xyz - pos;
		float range = pr.w;
		float dist2 = dot(to_light, to_light);
		if (dist2 < range * range) {
			float dist = sqrt(max(dist2, 1.0));
			vec3 ldir = to_light / dist;
			float atten = vc_omni_attenuation(dist, 1.0 / range, vc.point_light_color_energy[p].w);
			// Single midpoint transmittance probe gives realistic volumetric glow inside cloud cavities.
			float mid_d = vc_sample_density(pos + to_light * 0.45, false, weather_tex, shape_tex, detail_tex, hp1_tex, hp2_tex);
			float p_od = mid_d * dist * sigma_t * 0.55;
			float p_trans = exp(-p_od) * 0.6 + exp(-p_od * 0.35) * 0.4;
			float p_phase = mix(VC_INV_4PI, vc_hg_phase(dot(rd, ldir), 0.35), 0.45);
			point_lit += vc.point_light_color_energy[p].rgb * atten * p_trans * (p_phase * 4.0 * VC_PI);
		}
	}

	// Upward-probe cloud-bottom ambient occlusion: darkens crevices & dense cumulus undersides.
	float vertical_ao = mix(0.24, 1.0, smoothstep(0.0, 0.72, height_frac));
	float up_occlusion = 1.0;
	if (vc.ambient_occlusion_strength > 0.001) {
		vec3 up_pos = pos + vec3(0.0, thickness * 0.15, 0.0);
		float up_d = vc_sample_density(up_pos, false, weather_tex, shape_tex, detail_tex, hp1_tex, hp2_tex);
		up_occlusion = mix(1.0, exp(-up_d * 4.2), 0.65);
	}
	float ao = mix(1.0, vertical_ao * up_occlusion, vc.ambient_occlusion_strength);
	vec3 ambient_lit = sky_ambient * ao;

	return sun_lit + point_lit + ambient_lit;
}

// Main energy-conserving Beer-Lambert volumetric cloud raymarcher with 2-tier empty-space skipping.
// Returns vec4(in_scattered_radiance.rgb, transmittance) and outputs effective cloud distance.
vec4 vc_march_cloud(
		vec3 ro,
		vec3 rd,
		float max_scene_dist,
		float jitter,
		sampler2D sky_lut,
		sampler2D weather_tex,
		sampler3D shape_tex,
		sampler3D detail_tex,
		sampler2D hp1_tex,
		sampler2D hp2_tex,
		sampler2D trans_lut,
		out float out_cloud_dist) {
	out_cloud_dist = max_scene_dist;

	float t_start, t_end;
	if (!vc_intersect_cloud_layer(ro, rd, max_scene_dist, t_start, t_end)) {
		return vec4(0.0, 0.0, 0.0, 1.0);
	}

	// Sky ambient & physical atmosphere transmittance sampled once per ray.
	float mid_alt_m = 0.5 * (vc.cloud_floor + vc.cloud_ceiling);
	vec3 sun_transmittance = vc_sample_transmittance(trans_lut, mid_alt_m, vc.sun_direction.y);
	vec3 sec_transmittance = (vc.secondary_light_energy > 0.001)
			? vc_sample_transmittance(trans_lut, mid_alt_m, vc.secondary_light_dir.y)
			: vec3(1.0);

	vec3 sky_ambient = vc.ambient_color;
	if (vc.sky_lut_active > 0.5 && vc.ambient_sky_affect > 0.001) {
		// Weight heavily toward zenith Rayleigh blue sky rather than whitish sun-horizon Mie haze
		// so cloud undersides retain natural cool blue-grey shadows instead of washing out white.
		vec3 zenith_sky = vc_sample_sky_lut(sky_lut, vec3(0.0, 1.0, 0.0));
		vec3 mid_sky = vc_sample_sky_lut(sky_lut, normalize(vec3(-vc.sun_direction.x * 0.35, 0.55, -vc.sun_direction.z * 0.35)));
		vec3 dome = zenith_sky * 0.70 + mid_sky * 0.30;
		sky_ambient = mix(vc.ambient_color, dome, vc.ambient_sky_affect);
	}

	int steps = clamp(vc.max_steps, 16, 256);
	float march_len = t_end - t_start;
	float base_ds = march_len / float(steps);
	float thickness = max(vc.cloud_ceiling - vc.cloud_floor, 10.0);
	float min_ds = clamp(thickness / float(steps) * 0.45, 22.0, 110.0);
	float max_fine_ds = max(base_ds * 0.85, min_ds);
	float dist_growth = 2.6 / float(steps);

	float init_fine_ds = min(min_ds + t_start * dist_growth, max_fine_ds);
	float t = t_start + init_fine_ds * jitter;
	float transmittance = 1.0;
	vec3 accum_light = vec3(0.0);
	float weighted_dist = 0.0;
	float total_weight = 0.0;
	float cos_theta = dot(rd, vc.sun_direction);
	float ext_scale = (3000.0 / thickness) * 0.022;

	bool in_cloud = false;
	int empty_fine_steps = 0;
	int max_iters = steps + steps / 2;

	for (int i = 0; i < max_iters; ++i) {
		if (t >= t_end || transmittance < 0.01) {
			break;
		}
		// Distance-adaptive step size: fine ~40-100m steps near the camera (prevents slicing when
		// looking horizontally inside the cloud layer), scaling smoothly for distant horizon rays.
		float fine_ds = min(min_ds + t * dist_growth, max_fine_ds);
		float coarse_ds = fine_ds * 1.45;
		vec3 pos = ro + rd * t;

		if (!in_cloud) {
			float d_coarse = vc_sample_density(pos, false, weather_tex, shape_tex, detail_tex, hp1_tex, hp2_tex);
			if (d_coarse > 0.0005) {
				// Rewind one coarse step while always preserving per-pixel temporal jitter at t_start.
				t = max(t_start + init_fine_ds * jitter, t - coarse_ds);
				in_cloud = true;
				empty_fine_steps = 0;
				continue;
			}
			t += coarse_ds;
		} else {
			float d = vc_sample_density(pos, true, weather_tex, shape_tex, detail_tex, hp1_tex, hp2_tex);
			if (d > 0.0005) {
				empty_fine_steps = 0;
				float alt = length(pos - vec3(0.0, -vc.earth_radius_m, 0.0)) - vc.earth_radius_m;
				float h = clamp((alt - vc.cloud_floor) / thickness, 0.0, 1.0);

				vec3 lit = vc_evaluate_lighting(pos, rd, cos_theta, d, h, sky_ambient, sun_transmittance, sec_transmittance, weather_tex, shape_tex, detail_tex, hp1_tex, hp2_tex);

				// Energy-conserving analytical Beer-Lambert step integration (Frostbite / Hillaire).
				float sigma = d * ext_scale;
				float step_trans = exp(-sigma * fine_ds);
				vec3 S_int = lit * (1.0 - step_trans);

				accum_light += transmittance * S_int;

				float w = transmittance * (1.0 - step_trans);
				weighted_dist += t * w;
				total_weight += w;

				transmittance *= step_trans;
			} else {
				empty_fine_steps++;
				if (empty_fine_steps >= 6) {
					in_cloud = false;
				}
			}
			t += fine_ds;
		}
	}

	if (total_weight > 1e-5) {
		out_cloud_dist = weighted_dist / total_weight;
	} else {
		out_cloud_dist = t_end;
	}

	// Distant cloud aerial perspective dissolve toward sky LUT / horizon haze.
	float alpha = 1.0 - transmittance;
	if (alpha > 0.001 && vc.aerial_perspective_distance > 1.0) {
		float fade = 1.0 - exp(-out_cloud_dist / vc.aerial_perspective_distance);
		fade *= mix(0.55, 1.0, 1.0 - clamp(rd.y, 0.0, 1.0));
		vec3 haze = sky_ambient;
		if (vc.sky_lut_active > 0.5) {
			vec3 haze_dir = normalize(vec3(rd.x, max(rd.y, 0.08), rd.z));
			haze = vc_sample_sky_lut(sky_lut, haze_dir);
		}
		accum_light = mix(accum_light, haze * alpha, clamp(fade, 0.0, 0.92));
	}

	// Remap the early-out floor (0.01) cleanly to 0.0 so optically thick clouds fully occlude the HDR sun disc behind them.
	transmittance = clamp((transmittance - 0.01) / 0.99, 0.0, 1.0);
	return vec4(accum_light, transmittance);
}

// World-space 3D cloud-gap crepuscular rays (God Rays) using the 2D cloud shadow map.
// Returns vec4(additive_shaft_radiance.rgb, outside_shaft_darkening_factor).
// Extends smoothly into the translucent cloud base (no gap at cloud edges) and supports
// outside-shaft atmospheric darkening for dramatic contrast.
vec4 vc_march_god_rays(
		vec3 ro,
		vec3 rd,
		float max_dist,
		float jitter,
		sampler2D trans_lut,
		sampler2D cloud_shadow_tex) {
	if ((vc.god_rays_intensity <= 0.001 && vc.god_rays_shadow_darkening <= 0.001) || vc.god_rays_density <= 0.001 || vc.shadow_map_bounds.z <= 0.0) {
		return vec4(0.0, 0.0, 0.0, 1.0);
	}
	float sun_up = smoothstep(0.01, 0.14, vc.sun_direction.y);
	if (sun_up <= 0.001) {
		return vec4(0.0, 0.0, 0.0, 1.0);
	}

	float thickness = max(vc.cloud_ceiling - vc.cloud_floor, 10.0);
	// Extend shaft ceiling smoothly into the lower 15% of the cloud deck so beams connect flush with cloud bases.
	float shaft_top = vc.cloud_floor + thickness * 0.15;
	float t_max = min(max_dist, vc.god_rays_max_distance);
	if (ro.y >= shaft_top && rd.y >= 0.0) {
		return vec4(0.0, 0.0, 0.0, 1.0);
	}
	if (rd.y > 0.005 && ro.y < shaft_top) {
		t_max = min(t_max, (shaft_top - ro.y) / rd.y);
	}
	if (t_max <= 10.0) {
		return vec4(0.0, 0.0, 0.0, 1.0);
	}

	const int SHAFT_STEPS = 24;
	float inv_steps = 1.0 / float(SHAFT_STEPS);
	float dy = max(vc.sun_direction.y, 0.12);
	float h_scale = max(vc.cloud_floor * 1.35, 900.0);
	float thr_lo = clamp(vc.god_rays_threshold, 0.0, 0.85);
	float thr_hi = min(thr_lo + 0.58, 0.98);

	float lit_accum = 0.0;
	float shadow_accum = 0.0;
	float prev_t = 0.0;
	for (int i = 0; i < SHAFT_STEPS; ++i) {
		float u0 = (float(i) + jitter) * inv_steps;
		float u1 = float(i + 1) * inv_steps;
		float t = t_max * mix(u0, u0 * u0, 0.38);
		float t_next = t_max * mix(u1, u1 * u1, 0.38);
		float ds = max(t_next - prev_t, 1.0);
		prev_t = t_next;

		vec3 pos = ro + rd * t;
		if (pos.y >= shaft_top) {
			continue;
		}

		float t_plane = (vc.cloud_floor - pos.y) / dy;
		vec2 hit_xz = pos.xz + vc.sun_direction.xz * t_plane;
		vec2 uv = (hit_xz - vc.shadow_map_bounds.xy) * vc.shadow_map_bounds.z + 0.5;
		if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
			continue;
		}

		float raw_s = textureLod(cloud_shadow_tex, uv, 0.0).r;
		float lit = smoothstep(thr_lo, thr_hi, raw_s);
		float h_atten = exp(-max(pos.y, 0.0) / h_scale) * smoothstep(shaft_top, vc.cloud_floor * 0.90, pos.y);
		float dist_atten = exp(-t * 0.000055);
		float w = h_atten * dist_atten * ds;
		lit_accum += lit * w;
		shadow_accum += (1.0 - lit) * w;
	}

	float cos_theta = dot(rd, vc.sun_direction);
	float fwd_phase = min(vc_hg_phase(cos_theta, 0.76), 2.0);
	float phase = mix(VC_INV_4PI * 0.25, fwd_phase, 0.88);

	float mid_alt_m = 0.35 * vc.cloud_floor;
	vec3 sun_trans = vc_sample_transmittance(trans_lut, mid_alt_m, vc.sun_direction.y);
	float scatter = lit_accum * (0.00072 * vc.god_rays_density) * vc.god_rays_intensity;
	vec3 shafts = vc.sun_color * sun_trans * vc.sun_energy * sun_up * phase * scatter * 3.8;
	shafts = shafts / (1.0 + shafts * 0.65);

	// Outside-shaft atmospheric darkening: subtly darkens shadowed air columns between sunbeams to boost contrast.
	float total_accum = lit_accum + shadow_accum;
	float shadow_ratio = (total_accum > 1e-4) ? clamp(shadow_accum / total_accum, 0.0, 1.0) : 0.0;
	float shaft_depth = 1.0 - exp(-total_accum * 0.00028 * vc.god_rays_density);
	float dir_weight = mix(0.25, 1.0, smoothstep(-0.2, 0.85, cos_theta));
	float darkening = clamp(1.0 - vc.god_rays_shadow_darkening * shadow_ratio * shaft_depth * sun_up * dir_weight * 0.65, 0.38, 1.0);

	return vec4(shafts, darkening);
}
