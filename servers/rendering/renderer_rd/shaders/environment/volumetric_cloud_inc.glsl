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
}
vc;

float vc_remap(float v, float lo1, float hi1, float lo2, float hi2) {
	return lo2 + (v - lo1) * (hi2 - lo2) / max(hi1 - lo1, 1e-6);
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

// Analytical Nubis cumulus/stratus vertical profile (blended by cloud_type).
float vc_height_gradient(float h, float cloud_type) {
	// Cumulus profile: flat base, billowing rounded top.
	float cumulus = smoothstep(0.0, 0.12, h) * smoothstep(1.0, 0.58, h);
	// Stratus profile: flatter, lower, thinner deck.
	float stratus = smoothstep(0.0, 0.08, h) * smoothstep(0.55, 0.18, h);
	return mix(cumulus, stratus, clamp(cloud_type * vc.cloud_type_influence, 0.0, 1.0));
}

float vc_sample_density(
		vec3 world_pos,
		bool high_detail,
		sampler2D weather_tex,
		sampler3D shape_tex,
		sampler3D detail_tex) {
	float thickness = max(vc.cloud_ceiling - vc.cloud_floor, 10.0);
	float alt = length(world_pos - vec3(0.0, -vc.earth_radius_m, 0.0)) - vc.earth_radius_m;
	float h = (alt - vc.cloud_floor) / thickness;
	if (h <= 0.0 || h >= 1.0) {
		return 0.0;
	}

	float scale = max(vc.cloud_scale, 0.005);
	float weather_scale = 32000.0 * scale;
	float shape_scale = 5200.0 * scale;
	float detail_scale = 950.0 * scale;

	vec2 wind_xz = world_pos.xz - vc.wind_offset;
	vec2 weather_uv = wind_xz / weather_scale;
	vec4 weather = textureLod(weather_tex, weather_uv, 0.0);

	// Cloud type from decorrelated swapped-axis weather lookup.
	float cloud_type = 0.0;
	if (vc.cloud_type_influence > 0.001) {
		vec2 type_uv = wind_xz.yx / max(weather_scale * vc.cloud_type_scale, 100.0);
		float raw_type = textureLod(weather_tex, type_uv, 0.0).g;
		cloud_type = clamp((raw_type - 0.5) * vc.cloud_type_contrast + 0.5 + vc.cloud_type_bias, 0.0, 1.0);
	}

	float height_grad = vc_height_gradient(h, cloud_type);
	if (height_grad <= 0.001) {
		return 0.0;
	}

	// Base 3D Perlin-Worley shape.
	vec3 shape_pos = vec3(wind_xz.x, (alt - vc.cloud_floor) * vc.vertical_noise_detail, wind_xz.y) / shape_scale;
	vec4 shape_s = textureLod(shape_tex, shape_pos, 0.0);
	float low_freq_fbm = shape_s.g * 0.625 + shape_s.b * 0.25 + shape_s.a * 0.125;
	float base_cloud = vc_remap(shape_s.r, -(1.0 - low_freq_fbm), 1.0, 0.0, 1.0);
	base_cloud *= height_grad;

	// Weather coverage modulation + Nubis coverage-density coupling.
	float local_cov = clamp(mix(vc.coverage, vc.coverage * (0.45 + 0.85 * weather.r), 0.75), 0.0, 1.0);
	float cloud_with_cov = clamp(vc_remap(base_cloud, 1.0 - local_cov, 1.0, 0.0, 1.0), 0.0, 1.0);
	cloud_with_cov *= mix(1.0, local_cov, vc.coverage_density_influence);

	if (cloud_with_cov <= 0.001) {
		return 0.0;
	}

	if (high_detail && vc.detail_erosion > 0.001) {
		vec3 det_pos = vec3(world_pos.x - vc.detail_wind_offset.x, (alt - vc.cloud_floor) * vc.vertical_noise_detail, world_pos.z - vc.detail_wind_offset.y) / detail_scale;
		if (vc.curl_strength > 0.001) {
			float curl_n = textureLod(detail_tex, det_pos * 0.5, 0.0).a * 2.0 - 1.0;
			det_pos.xz += vec2(curl_n, -curl_n) * vc.curl_strength * (1.0 - h) * 0.35;
		}
		vec3 det_s = textureLod(detail_tex, det_pos, 0.0).rgb;
		float det_fbm = det_s.r * 0.625 + det_s.g * 0.25 + det_s.b * 0.125;
		// Nubis height transition: wispy cloud bases, billowy cauliflower tops.
		float billow_blend = clamp(h * max(vc.detail_inversion_height, 0.001), 0.0, 1.0);
		float detail_mod = mix(det_fbm, 1.0 - det_fbm, billow_blend);
		float erosion = detail_mod * vc.detail_erosion * mix(0.35, 0.85, 1.0 - cloud_with_cov);
		cloud_with_cov = clamp(vc_remap(cloud_with_cov, erosion, 1.0, 0.0, 1.0), 0.0, 1.0);
	}

	return cloud_with_cov * vc.density;
}

// Energy-conserving light march toward sun with multi-scattering octave approximation.
vec3 vc_evaluate_lighting(
		vec3 pos,
		float cos_theta,
		float local_density,
		float height_frac,
		vec3 sky_ambient,
		sampler2D weather_tex,
		sampler3D shape_tex,
		sampler3D detail_tex) {
	float thickness = max(vc.cloud_ceiling - vc.cloud_floor, 10.0);
	float light_dist = thickness * 0.85;
	int lsteps = clamp(vc.light_steps, 2, 16);

	float optical_depth = 0.0;
	float prev_t = 0.0;
	for (int i = 0; i < lsteps; ++i) {
		// Exponential step spacing: finer near the sample point, coarser far away.
		float frac = float(i + 1) / float(lsteps);
		float t = light_dist * frac * frac;
		float ds = t - prev_t;
		prev_t = t;

		vec3 lpos = pos + vc.sun_direction * t;
		float ld = vc_sample_density(lpos, i < 2, weather_tex, shape_tex, detail_tex);
		optical_depth += ld * ds;
	}

	// Scale-invariant absorption normalized to standard 3 km cloud thickness.
	float sigma_t = vc.light_absorption * (3000.0 / thickness) * 0.0065;
	float od = optical_depth * sigma_t;

	// Beer-Powder sugar effect (adds crisp rim brightening on thin edges).
	float powder = 1.0 - vc.powder_strength * exp(-local_density * thickness * 0.004);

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

	float sun_up = smoothstep(-0.08, 0.12, vc.sun_direction.y);
	vec3 sun_lit = vc.sun_color * vc.sun_energy * sun_up * direct_scatter * powder * 4.5;

	// Vertical ambient occlusion: cloud tops receive full sky dome, bottoms receive darker ground/cloud bounce.
	float vertical_ao = mix(0.32, 1.0, smoothstep(0.0, 0.75, height_frac));
	vec3 ambient_lit = sky_ambient * vertical_ao;

	return sun_lit + ambient_lit;
}

// Main energy-conserving Beer-Lambert volumetric cloud raymarcher.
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
		out float out_cloud_dist) {
	out_cloud_dist = max_scene_dist;

	float t_start, t_end;
	if (!vc_intersect_cloud_layer(ro, rd, max_scene_dist, t_start, t_end)) {
		return vec4(0.0, 0.0, 0.0, 1.0);
	}

	// Sky ambient sampled once per ray (cheap, physically coupled to AtmosphereRD when active).
	vec3 sky_ambient = vc.ambient_color;
	if (vc.sky_lut_active > 0.5 && vc.ambient_sky_affect > 0.001) {
		vec3 dome = vc_sample_sky_lut(sky_lut, vec3(0.0, 1.0, 0.0)) * 0.45 +
				vc_sample_sky_lut(sky_lut, normalize(vec3(vc.sun_direction.x, 0.35, vc.sun_direction.z))) * 0.55;
		sky_ambient = mix(vc.ambient_color, dome * 1.15, vc.ambient_sky_affect);
	}

	int steps = clamp(vc.max_steps, 16, 256);
	float march_len = t_end - t_start;
	float base_ds = march_len / float(steps);

	float t = t_start + base_ds * jitter;
	float transmittance = 1.0;
	vec3 accum_light = vec3(0.0);
	float weighted_dist = 0.0;
	float total_weight = 0.0;
	float cos_theta = dot(rd, vc.sun_direction);
	float thickness = max(vc.cloud_ceiling - vc.cloud_floor, 10.0);
	float ext_scale = (3000.0 / thickness) * 0.008;

	for (int i = 0; i < steps; ++i) {
		if (t >= t_end || transmittance < 0.01) {
			break;
		}
		vec3 pos = ro + rd * t;
		float d = vc_sample_density(pos, true, weather_tex, shape_tex, detail_tex);

		if (d > 0.0005) {
			float alt = length(pos - vec3(0.0, -vc.earth_radius_m, 0.0)) - vc.earth_radius_m;
			float h = clamp((alt - vc.cloud_floor) / thickness, 0.0, 1.0);

			vec3 lit = vc_evaluate_lighting(pos, cos_theta, d, h, sky_ambient, weather_tex, shape_tex, detail_tex);

			// Energy-conserving analytical Beer-Lambert step integration (Frostbite / Hillaire).
			float sigma = d * ext_scale;
			float step_trans = exp(-sigma * base_ds);
			vec3 S_int = lit * (1.0 - step_trans);

			accum_light += transmittance * S_int;

			float w = transmittance * (1.0 - step_trans);
			weighted_dist += t * w;
			total_weight += w;

			transmittance *= step_trans;
		}

		t += base_ds;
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

	return vec4(accum_light, transmittance);
}
