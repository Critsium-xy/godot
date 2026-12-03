// GGX VNDF + Lambertian BRDF for Godot Path Tracing.
// Based on "Crash Course in BRDF Implementation" by Jakub Boksansky (MIT License).
// Trimmed to the active GGX height-correlated VNDF + Lambertian + multi-scatter path.

#define DIFFUSE_TYPE 1
#define SPECULAR_TYPE 2

#define PI 3.141592653589f
#define ONE_OVER_PI 0.318309886183f
#define TWO_PI 6.283185307179f
#define MIN_DIELECTRICS_F0 0.04f

#ifndef RT_SHADING_NORMAL_CLAMP_ENABLED
#define RT_SHADING_NORMAL_CLAMP_ENABLED 1
#endif

#ifndef RT_SHADING_NORMAL_CLAMP_THRESHOLD
#define RT_SHADING_NORMAL_CLAMP_THRESHOLD 0.4f
#endif

#ifndef RT_BELOW_HEMISPHERE_RECOVERY_ENABLED
#define RT_BELOW_HEMISPHERE_RECOVERY_ENABLED 1
#endif

struct MaterialProperties {
	vec3 baseColor;
	float metalness;
	float roughness;
	float dielectricF0;
};

struct BrdfData {
	vec3 specularF0;
	vec3 diffuseReflectance;

	float roughness;
	float alpha;
	float alphaSquared;

	vec3 F;

	vec3 V;
	vec3 N;
	vec3 H;
	vec3 L;

	float NdotL;
	float NdotV;
	float LdotH;
	float NdotH;
	float VdotH;

	bool Vbackfacing;
	bool Lbackfacing;
};

float luminance(vec3 rgb) {
	return dot(rgb, vec3(0.2126f, 0.7152f, 0.0722f));
}

vec3 baseColorToSpecularF0(vec3 baseColor, float metalness, float dielectricF0) {
	return mix(vec3(dielectricF0), baseColor, metalness);
}

vec3 baseColorToDiffuseReflectance(vec3 baseColor, float metalness) {
	return baseColor * (1.0f - metalness);
}

// Quaternion rotation from input unit vector v to (0, 0, 1).
vec4 getRotationToZAxis(vec3 v) {
	if (v.z < -0.99999f) {
		return vec4(1.0f, 0.0f, 0.0f, 0.0f);
	}
	return normalize(vec4(v.y, -v.x, 0.0f, 1.0f + v.z));
}

vec4 invertRotation(vec4 q) {
	return vec4(-q.x, -q.y, -q.z, q.w);
}

vec3 rotatePoint(vec4 q, vec3 v) {
	const vec3 qAxis = q.xyz;
	return 2.0f * dot(qAxis, v) * qAxis + (q.w * q.w - dot(qAxis, qAxis)) * v + 2.0f * q.w * cross(qAxis, v);
}

// Cosine-weighted hemisphere sampling around +Z.
vec3 sampleHemisphere(vec2 u) {
	float a = sqrt(u.x);
	float b = TWO_PI * u.y;
	return vec3(a * cos(b), a * sin(b), sqrt(max(0.0f, 1.0f - u.x)));
}

// Schlick Fresnel with Schuler shadowed F90.
float shadowedF90(vec3 F0) {
	return min(1.0f, (1.0f / MIN_DIELECTRICS_F0) * luminance(F0));
}

vec3 evalFresnel(vec3 f0, float f90, float NdotS) {
	return f0 + (f90 - f0) * pow(1.0f - NdotS, 5.0f);
}

// GGX NDF & Smith masking/shadowing terms.
float GGX_D(float alphaSquared, float NdotH) {
	// Cancellation-free form: avoids (alphaSquared - 1.0) rounding to -1.0 in float32 when alphaSquared < 3e-8.
	float oneMinusNdotH2 = max(0.0f, 1.0f - NdotH * NdotH);
	float b = oneMinusNdotH2 + alphaSquared * (NdotH * NdotH);
	return alphaSquared / (PI * b * b);
}

float Smith_G1_GGX(float alpha, float NdotS, float alphaSquared, float NdotSSquared) {
	return 2.0f / (sqrt(((alphaSquared * (1.0f - NdotSSquared)) + NdotSSquared) / NdotSSquared) + 1.0f);
}

// Height-correlated Smith G2 / (4 * NdotL * NdotV) (Lagarde & de Rousiers).
float Smith_G2_Height_Correlated_GGX_Lagarde(float alphaSquared, float NdotL, float NdotV) {
	float a = NdotV * sqrt(alphaSquared + NdotL * (NdotL - alphaSquared * NdotL));
	float b = NdotL * sqrt(alphaSquared + NdotV * (NdotV - alphaSquared * NdotV));
	return 0.5f / (a + b);
}

float Smith_G2_Over_G1_Height_Correlated(float alpha, float alphaSquared, float NdotL, float NdotV) {
	float G1V = Smith_G1_GGX(alpha, NdotV, alphaSquared, NdotV * NdotV);
	float G1L = Smith_G1_GGX(alpha, NdotL, alphaSquared, NdotL * NdotL);
	return G1L / (G1V + G1L - G1V * G1L);
}

// GGX VNDF sampling (Heitz 2018).
vec3 sampleGGXVNDF(vec3 Ve, vec2 alpha2D, vec2 u) {
	vec3 Vh = normalize(vec3(alpha2D.x * Ve.x, alpha2D.y * Ve.y, Ve.z));
	float lensq = Vh.x * Vh.x + Vh.y * Vh.y;
	vec3 T1 = lensq > 0.0f ? vec3(-Vh.y, Vh.x, 0.0f) * inversesqrt(lensq) : vec3(1.0f, 0.0f, 0.0f);
	vec3 T2 = cross(Vh, T1);

	float r = sqrt(u.x);
	float phi = TWO_PI * u.y;
	float t1 = r * cos(phi);
	float t2 = r * sin(phi);
	float s = 0.5f * (1.0f + Vh.z);
	t2 = mix(sqrt(max(0.0f, 1.0f - t1 * t1)), t2, s);

	vec3 Nh = t1 * T1 + t2 * T2 + sqrt(max(0.0f, 1.0f - t1 * t1 - t2 * t2)) * Vh;
	return normalize(vec3(alpha2D.x * Nh.x, alpha2D.y * Nh.y, max(0.0f, Nh.z)));
}

float sampleGGXVNDFReflectionPdf(float alpha, float alphaSquared, float NdotH, float NdotV, float LdotH) {
	NdotH = max(0.00001f, NdotH);
	NdotV = max(0.00001f, NdotV);
	return (GGX_D(max(1e-8f, alphaSquared), NdotH) * Smith_G1_GGX(alpha, NdotV, alphaSquared, NdotV * NdotV)) / (4.0f * NdotV);
}

// Multi-scattering energy compensation approximation for GGX.
vec3 evalMultiScatterApproximation(float alpha, float NdV, vec3 F0) {
	float r4 = alpha * alpha;
	float nv0 = 0.2f * alpha;
	float nv1 = 0.32f * alpha + 1.94f * r4;
	float Ems = mix(nv1, nv0, clamp(NdV, 0.0f, 1.0f));
	return 1.0f + F0 * Ems;
}

vec3 sampleSpecularMicrofacet(vec3 Vlocal, float alpha, float alphaSquared, vec3 specularF0, vec2 u, out vec3 weight) {
	vec3 Hlocal = (alpha == 0.0f) ? vec3(0.0f, 0.0f, 1.0f) : sampleGGXVNDF(Vlocal, vec2(alpha, alpha), u);
	vec3 Llocal = reflect(-Vlocal, Hlocal);

	float HdotL = clamp(dot(Hlocal, Llocal), 0.00001f, 1.0f);
	float NdotL = clamp(Llocal.z, 0.00001f, 1.0f);
	float NdotV = clamp(Vlocal.z, 0.00001f, 1.0f);
	vec3 F = evalFresnel(specularF0, shadowedF90(specularF0), HdotL);
	vec3 ms = evalMultiScatterApproximation(alpha, NdotV, specularF0);

	weight = ms * F * Smith_G2_Over_G1_Height_Correlated(alpha, alphaSquared, NdotL, NdotV);
	return Llocal;
}

vec3 evalMicrofacet(const BrdfData data) {
	float D = GGX_D(max(1e-8f, data.alphaSquared), data.NdotH);
	float G2 = Smith_G2_Height_Correlated_GGX_Lagarde(data.alphaSquared, data.NdotL, data.NdotV);
	vec3 ms = evalMultiScatterApproximation(data.alpha, data.NdotV, data.specularF0);
	return ms * data.F * (G2 * D * data.NdotL);
}

vec3 evalLambertian(const BrdfData data) {
	return data.diffuseReflectance * (ONE_OVER_PI * data.NdotL);
}

// Clamps shading normal toward geometry normal at grazing angles to prevent below-hemisphere rejections.
vec3 clampShadingNormal(vec3 shading_n, vec3 geometry_n, vec3 V, float threshold) {
#if RT_SHADING_NORMAL_CLAMP_ENABLED
	float NdotV_geo = dot(geometry_n, V);
	vec3 clamped_n = shading_n;
	if (NdotV_geo < threshold) {
		float t = max(0.0f, NdotV_geo) / max(0.0001f, threshold);
		clamped_n = normalize(mix(geometry_n, shading_n, t));
	}
	float NdotV_sh = dot(clamped_n, V);
	if (NdotV_sh <= 0.01f && NdotV_geo > 0.01f) {
		float denom = max(NdotV_geo - NdotV_sh, 0.0001f);
		float blend_to_geo = clamp((0.02f - NdotV_sh) / denom, 0.0f, 1.0f);
		clamped_n = normalize(mix(clamped_n, geometry_n, blend_to_geo));
	}
	return clamped_n;
#else
	return shading_n;
#endif
}

vec3 mirrorDirectionAcrossPlane(vec3 dir, vec3 geometry_n) {
	float c = dot(dir, geometry_n);
	if (c >= 0.0f) {
		return dir;
	}
	return normalize(dir - 2.0f * c * geometry_n);
}

bool recoverBelowHemisphereSample(vec3 rejected_dir, vec3 geometry_n, out vec3 recovered_dir) {
#if RT_BELOW_HEMISPHERE_RECOVERY_ENABLED
	recovered_dir = mirrorDirectionAcrossPlane(rejected_dir, geometry_n);
	return true;
#else
	recovered_dir = rejected_dir;
	return false;
#endif
}

BrdfData prepareBRDFData(vec3 N, vec3 L, vec3 V, MaterialProperties material) {
	BrdfData data;
	data.V = V;
	data.N = N;
	vec3 h_sum = L + V;
	float h_len_sq = dot(h_sum, h_sum);
	data.H = (h_len_sq > 1e-12f) ? normalize(h_sum) : N;
	data.L = L;

	float NdotL = dot(N, L);
	float NdotV = dot(N, V);
	data.Vbackfacing = (NdotV <= 0.0f);
	data.Lbackfacing = (NdotL <= 0.0f);

	data.NdotL = clamp(NdotL, 0.00001f, 1.0f);
	data.NdotV = clamp(NdotV, 0.00001f, 1.0f);
	data.LdotH = clamp(dot(L, data.H), 0.0f, 1.0f);
	data.NdotH = clamp(dot(N, data.H), 0.0f, 1.0f);
	data.VdotH = clamp(dot(V, data.H), 0.0f, 1.0f);

	data.specularF0 = baseColorToSpecularF0(material.baseColor, material.metalness, material.dielectricF0);
	data.diffuseReflectance = baseColorToDiffuseReflectance(material.baseColor, material.metalness);

	data.roughness = material.roughness;
	data.alpha = material.roughness * material.roughness;
	data.alphaSquared = data.alpha * data.alpha;
	data.F = evalFresnel(data.specularF0, shadowedF90(data.specularF0), data.LdotH);

	return data;
}

void evalCombinedBRDFSeparate(vec3 N, vec3 L, vec3 V, MaterialProperties material, out vec3 outDiffuse, out vec3 outSpecular) {
	outDiffuse = vec3(0.0f);
	outSpecular = vec3(0.0f);
	const BrdfData data = prepareBRDFData(N, L, V, material);
	if (data.Vbackfacing || data.Lbackfacing) {
		return;
	}
	outSpecular = evalMicrofacet(data);
	outDiffuse = (vec3(1.0f) - data.F) * evalLambertian(data);
}

// Combined solid-angle PDF of sampling direction L under the same lobe selection probability
// used by shade_and_bounce (for Balance Heuristic MIS against area light NEE).
float evalCombinedBRDFPdf(vec3 N, vec3 L, vec3 V, MaterialProperties material, float brdfSpecProb) {
	const BrdfData data = prepareBRDFData(N, L, V, material);
	if (data.Vbackfacing || data.Lbackfacing) {
		return 0.0f;
	}
	float diff_pdf = data.NdotL * ONE_OVER_PI;
	// Delta specular lobe has zero solid-angle density for NEE directions (mirror bounce uses prev_is_delta).
	float spec_pdf = (data.alpha < 1e-4f) ? 0.0f : sampleGGXVNDFReflectionPdf(data.alpha, data.alphaSquared, data.NdotH, data.NdotV, data.LdotH);
	return brdfSpecProb * spec_pdf + (1.0f - brdfSpecProb) * diff_pdf;
}

bool evalIndirectCombinedBRDF(vec2 u, vec3 shadingNormal, vec3 geometryNormal, vec3 V, MaterialProperties material, const int brdfType, out vec3 rayDirection, out vec3 sampleWeight, vec4 debug) {
	vec4 qRotationToZ = getRotationToZAxis(shadingNormal);
	vec3 Vlocal = rotatePoint(qRotationToZ, V);
	if (Vlocal.z <= 0.0f) {
		sampleWeight = vec3(0.0f);
		return false;
	}
	const vec3 Nlocal = vec3(0.0f, 0.0f, 1.0f);
	vec3 rayDirectionLocal = vec3(0.0f);

	float alpha = material.roughness * material.roughness;
	vec3 specularF0 = baseColorToSpecularF0(material.baseColor, material.metalness, material.dielectricF0);

	if (brdfType == DIFFUSE_TYPE) {
		rayDirectionLocal = sampleHemisphere(u);
		sampleWeight = baseColorToDiffuseReflectance(material.baseColor, material.metalness);
		vec3 Hspecular = (alpha == 0.0f) ? Nlocal : sampleGGXVNDF(Vlocal, vec2(alpha, alpha), u);
		float VdotH = clamp(dot(Vlocal, Hspecular), 0.00001f, 1.0f);
		sampleWeight *= (vec3(1.0f) - evalFresnel(specularF0, shadowedF90(specularF0), VdotH));
	} else if (brdfType == SPECULAR_TYPE) {
		rayDirectionLocal = sampleSpecularMicrofacet(Vlocal, alpha, alpha * alpha, specularF0, u, sampleWeight);
	}

	rayDirection = normalize(rotatePoint(invertRotation(qRotationToZ), rayDirectionLocal));

	if (any(isnan(sampleWeight)) || any(isinf(sampleWeight)) || luminance(sampleWeight) <= 0.0f) {
		sampleWeight = vec3(0.0f);
		return false;
	}

	if (dot(geometryNormal, rayDirection) <= 0.0f) {
		return false;
	}

	return true;
}
