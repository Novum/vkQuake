/* OpenPBR Surface (v1.1) reflection model for punctual lights and ambient
 * light. No resource declarations: the caller fills OpenPBRParams and gets a
 * prepared OpenPBRSurface for one view direction, then evaluates lights.
 *
 * Lobes: fuzz (Zeltner sheen LTC) over coat (GGX dielectric, absorption and
 * darkening) over a base mixing metal (F82-tint) with a dielectric (GGX
 * specular over energy-preserving Oren-Nayar). Thin film applies to the base
 * specular lobes. Layers combine by albedo scaling at the view direction.
 * Fits and layering follow the MaterialX open_pbr_surface graph (Apache-2.0).
 *
 * Transmission: every transmissive surface is taken for a thin sheet that
 * scatters what enters it. transmission_weight is the share of the dielectric
 * base that is such a sheet and not an opaque one. What a sheet scatters
 * leaves it on both sides: half on the side the light came in at, as diffuse
 * reflection in transmission_color, and half on the far side, where it is
 * OpenPBRSurface.transmission, the response to light arriving there.
 * transmission_scatter_anisotropy moves the split: 1 for all of it across,
 * -1 for all of it back. Nothing is refracted and nothing behind the surface
 * shows through it.
 *
 * Subsurface: subsurface_weight is the share of the dielectric base whose
 * diffuse light scatters below the surface. Part of it bleeds past the
 * terminator, by sss_wrap; half of it crosses and leaves the far side, where
 * it is OpenPBRSurface.subsurface, tinted by subsurface_color and its radius.
 * Not modelled: dispersion, volume absorption and the paths light takes
 * inside a solid; a surface is a sheet whatever its thickness.
 */
#ifndef QUIVER_OPENPBR_GLSL
#define QUIVER_OPENPBR_GLSL

const float OPBR_PI = 3.14159265358979323846;
const float OPBR_EPS = 1e-7;
/* Punctual lights alias on a mirror; this keeps the highlight a few pixels wide. */
const float OPBR_MIN_ALPHA = 0.003;

/* The scene pipeline keeps sRGB-encoded values in its UNORM targets, while this
 * model works in scene-linear radiance. Convert the base-colour texture on the
 * way in and the lit result on the way out. The exponents match the screen
 * effects stage's own pow(2.2) decode, so the round trip is exact. */
vec3 OPBR_SRGBToLinear (vec3 c) { return pow (max (c, vec3 (0.0)), vec3 (2.2)); }
vec3 OPBR_LinearToSRGB (vec3 c) { return pow (max (c, vec3 (0.0)), vec3 (1.0 / 2.2)); }

struct OpenPBRParams
{
	vec3 base_color; float base_weight;
	float base_diffuse_roughness, base_metalness;
	float specular_weight; vec3 specular_color;
	float specular_roughness, specular_ior, specular_roughness_anisotropy;
	float subsurface_weight; vec3 subsurface_color;
	float subsurface_radius; vec3 subsurface_radius_scale; float subsurface_scatter_anisotropy;
	float geometry_thin_walled;
	float transmission_weight; vec3 transmission_color; float transmission_scatter_anisotropy;
	float coat_weight; vec3 coat_color;
	float coat_roughness, coat_roughness_anisotropy, coat_ior, coat_darkening;
	float fuzz_weight; vec3 fuzz_color; float fuzz_roughness;
	float thin_film_weight, thin_film_thickness, thin_film_ior; /* thickness in micrometres */
	float emission_luminance; vec3 emission_color;
};

struct OpenPBRSurface
{
	vec3 N, Nc, V, T, B;      /* base normal, coat normal, view, base tangent frame */
	vec3 Tc, Bc;              /* coat tangent frame */
	vec3 Vt, Vc;              /* V in the base and coat frames */
	float NdotV, NcdotV;
	vec3 diffuse_color;       /* albedo of the dielectric's base: what is opaque of it, and what a sheet scatters back */
	float diffuse_roughness;
	float sss_wrap;           /* the share of the diffuse that scatters below the surface, and how far it bleeds past the terminator */
	float metalness;
	vec3 metal_f0, metal_f82; float metal_weight;
	float eta;                /* dielectric IOR after specular_weight and coat */
	vec3 specular_tint;
	vec2 alpha;               /* base GGX alpha along T and B */
	float coat_weight, coat_ior, coat_f0; vec2 coat_alpha;
	vec3 under_coat;          /* colour the coat applies to everything below it */
	float under_fuzz;         /* fraction of light reaching below the fuzz */
	vec3 fuzz; float fuzz_roughness;
	float film_weight, film_thickness_nm, film_ior;
	/* Albedo-scaling terms at V, shared by every light. */
	vec3 dielectric_comp, metal_comp; float coat_comp;
	vec3 under_specular;      /* 1 - dielectric specular albedo */
	vec3 emission;
	/* Response to isotropic ambient light arriving as irradiance / PI. */
	vec3 ambient_diffuse, ambient_specular;
	/* Response to light arriving on the far side, as irradiance / PI. */
	vec3 transmission;
	vec3 subsurface;          /* the same for light that scattered below the surface and came out its far side */
};

float OPBR_Sqr (float x) { return x * x; }
float OPBR_Pow5 (float x) { float x2 = x * x; return x2 * x2 * x; }
float OPBR_IorToF0 (float ior) { return OPBR_Sqr ((ior - 1.0) / (ior + 1.0)); }
vec3 OPBR_F0ToIor (vec3 f0) { vec3 s = sqrt (clamp (f0, 0.01, 0.99)); return (vec3 (1.0) + s) / (vec3 (1.0) - s); }

void OPBR_Basis (vec3 n, out vec3 t, out vec3 b)
{
	float s = n.z >= 0.0 ? 1.0 : -1.0;
	float a = -1.0 / (s + n.z), c = n.x * n.y * a;
	t = vec3 (1.0 + s * n.x * n.x * a, s * c, -s * n.x);
	b = vec3 (c, s + n.y * n.y * a, -n.y);
}

/* ---- Fresnel ---- */
float OPBR_FresnelDielectric (float cosTheta, float ior)
{
	float c = cosTheta, g2 = ior * ior + c * c - 1.0;
	if (g2 < 0.0) return 1.0;
	float g = sqrt (g2);
	return 0.5 * OPBR_Sqr ((g - c) / (g + c)) * (1.0 + OPBR_Sqr (((g + c) * c - 1.0) / ((g - c) * c + 1.0)));
}

/* Hoffman's F82-tint generalisation of Schlick, with F90 = 1. */
vec3 OPBR_FresnelF82 (float cosTheta, vec3 f0, vec3 f82)
{
	const float mu = 1.0 / 7.0;
	const float factor = 1.0 / (mu * 0.39657), schlick = 0.46266; /* (1-mu)^6 and (1-mu)^5 */
	float x = clamp (cosTheta, 0.0, 1.0), x1 = 1.0 - x;
	vec3 a = mix (f0, vec3 (1.0), schlick) * (vec3 (1.0) - f82) * factor;
	return max (mix (f0, vec3 (1.0), OPBR_Pow5 (x1)) - a * x * (OPBR_Pow5 (x1) * x1), vec3 (0.0));
}

vec2 OPBR_DielectricPolarized (float cosTheta, float ior)
{
	float c2 = OPBR_Sqr (clamp (cosTheta, 0.0, 1.0)), s2 = 1.0 - c2;
	float t0 = max (ior * ior - s2, 0.0), t1 = t0 + c2, t2 = 2.0 * sqrt (t0) * cosTheta;
	float rs = (t1 - t2) / (t1 + t2);
	float t3 = c2 * t0 + s2 * s2, t4 = t2 * s2;
	return vec2 (rs * (t3 - t4) / (t3 + t4), rs);
}

vec3 OPBR_FilmSensitivity (float opd, vec3 shift)
{
	float phase = 2.0 * OPBR_PI * opd;
	const vec3 val = vec3 (5.4856e-13, 4.4201e-13, 5.2481e-13);
	const vec3 pos = vec3 (1.6810e+06, 1.7953e+06, 2.2084e+06);
	const vec3 var = vec3 (4.3278e+09, 9.3046e+09, 6.6121e+09);
	vec3 xyz = val * sqrt (2.0 * OPBR_PI * var) * cos (pos * phase + shift) * exp (-var * phase * phase);
	xyz.x += 9.7470e-14 * sqrt (2.0 * OPBR_PI * 4.5282e+09) * cos (2.2399e+06 * phase + shift.x) * exp (-4.5282e+09 * phase * phase);
	return xyz / 1.0685e-7;
}

/* Belcour and Barla's thin-film Airy reflectance over a substrate whose own
 * reflectance at the refracted angle is `base` and whose index is `eta3`. Both
 * polarisations see the whole of `base`: halving it, as MaterialX does for
 * Schlick substrates, makes a film absorb half the light of a perfect mirror. */
vec3 OPBR_FresnelFilm (float cosTheta, float filmIor, float thicknessNm, vec3 base, vec3 eta3)
{
	const mat3 XYZ_TO_RGB = mat3 (2.3706743, -0.5138850, 0.0052982, -0.9000405, 1.4253036, -0.0146949, -0.4706338, 0.0885814, 1.0093968);
	float eta2 = max (filmIor, 1.0);
	float cosThetaT = sqrt (max (1.0 - (1.0 - OPBR_Sqr (cosTheta)) / (eta2 * eta2), 0.0));
	vec2 R12 = cosThetaT <= 0.0 ? vec2 (1.0) : OPBR_DielectricPolarized (cosTheta, eta2);
	vec2 T121 = vec2 (1.0) - R12;
	vec3 R23 = base;
	float cosB = cos (atan (eta2));
	vec2 phi21 = vec2 (cosTheta < cosB ? 0.0 : OPBR_PI, OPBR_PI);
	vec3 phi23 = mix (vec3 (0.0), vec3 (OPBR_PI), lessThan (eta3, vec3 (eta2)));
	float opd = 2.0 * eta2 * cosThetaT * thicknessNm * 1.0e-9;
	vec3 I = vec3 (0.0);
	for (int polarisation = 0; polarisation < 2; ++polarisation)
	{
		float r12 = polarisation == 0 ? R12.x : R12.y, t121 = polarisation == 0 ? T121.x : T121.y;
		float phase = polarisation == 0 ? phi21.x : phi21.y;
		vec3 r123 = sqrt (max (r12 * R23, vec3 (0.0)));
		vec3 Rs = (t121 * t121 * R23) / (vec3 (1.0) - r12 * R23);
		I += r12 + Rs;
		vec3 Cm = Rs - t121;
		for (int m = 1; m <= 2; ++m)
		{
			Cm *= r123;
			I += Cm * 2.0 * OPBR_FilmSensitivity (float (m) * opd, float (m) * (phi23 + vec3 (phase)));
		}
	}
	return clamp (XYZ_TO_RGB * (I * 0.5), 0.0, 1.0);
}

/* ---- GGX ---- */
/* Rational fit to the GGX directional albedo: returns the F0 and F90 weights. */
vec2 OPBR_GGXAlbedoAB (float NdotV, float alpha)
{
	float x = NdotV, y = alpha, x2 = x * x, y2 = y * y;
	vec4 r = vec4 (0.1003, 0.9345, 1.0, 1.0) +
		vec4 (-0.6303, -2.323, -1.765, 0.2281) * x +
		vec4 (9.748, 2.229, 8.263, 15.94) * y +
		vec4 (-2.038, -3.748, 11.53, -55.83) * x * y +
		vec4 (29.34, 1.424, 28.96, 13.08) * x2 +
		vec4 (-8.245, -0.7684, -7.507, 41.26) * y2 +
		vec4 (-26.44, 1.436, -36.11, 54.9) * x2 * y +
		vec4 (19.99, 0.2913, 15.86, 300.2) * x * y2 +
		vec4 (-5.448, 0.6286, 33.37, -285.1) * x2 * y2;
	return clamp (r.xy / r.zw, 0.0, 1.0);
}

/* Turquin's multiple-scattering factor for a lobe with average Fresnel Fss. */
vec3 OPBR_EnergyCompensation (vec2 ab, vec3 Fss)
{
	float Ess = max (ab.x + ab.y, 1e-4);
	return vec3 (1.0) + Fss * ((1.0 - Ess) / Ess);
}

/* D * G / (4 NdotL NdotV) for anisotropic GGX with height-correlated Smith. */
float OPBR_GGX (vec3 Ht, vec3 Vt, vec3 Lt, vec2 alpha)
{
	vec3 stretched = vec3 (Ht.xy / alpha, Ht.z);
	float d = 1.0 / (OPBR_PI * alpha.x * alpha.y * OPBR_Sqr (dot (stretched, stretched)));
	float lambdaV = Lt.z * length (vec3 (Vt.xy * alpha, Vt.z));
	float lambdaL = Vt.z * length (vec3 (Lt.xy * alpha, Lt.z));
	return d * 0.5 / max (lambdaV + lambdaL, 1e-6);
}

vec2 OPBR_Alpha (float roughness, float anisotropy)
{
	float invert = 1.0 - clamp (anisotropy, 0.0, 1.0);
	float ax = roughness * roughness * sqrt (2.0 / (invert * invert + 1.0));
	return max (vec2 (ax, invert * ax), vec2 (OPBR_MIN_ALPHA));
}

/* ---- Diffuse: energy-preserving Oren-Nayar ---- */
const float OPBR_FUJII_1 = 0.5 - 2.0 / (3.0 * OPBR_PI);
const float OPBR_FUJII_2 = 2.0 / 3.0 - 28.0 / (15.0 * OPBR_PI);

float OPBR_FujiiAlbedo (float cosTheta, float roughness)
{
	float A = 1.0 / (1.0 + OPBR_FUJII_1 * roughness), B = roughness * A;
	float c = clamp (cosTheta, 1e-4, 1.0), Si = sqrt (max (0.0, 1.0 - c * c));
	float G = Si * (acos (c) - Si * c) + 2.0 * ((Si / c) * (1.0 - Si * Si * Si) - Si) / 3.0;
	return A + B * G / OPBR_PI;
}

vec3 OPBR_DiffuseMultiScatter (vec3 color, float avgAlbedo)
{
	return color * color * avgAlbedo / (vec3 (1.0) - color * max (0.0, 1.0 - avgAlbedo));
}

/* PI * f: a Lambert surface returns `color`. */
vec3 OPBR_Diffuse (float NdotV, float NdotL, float LdotV, float roughness, vec3 color, float albedoV)
{
	if (roughness <= 0.0) return color;
	float s = LdotV - NdotL * NdotV;
	float stinv = s > 0.0 ? s / max (max (NdotL, NdotV), 1e-4) : s;
	float A = 1.0 / (1.0 + OPBR_FUJII_1 * roughness);
	float avg = A * (1.0 + OPBR_FUJII_2 * roughness);
	vec3 multi = OPBR_DiffuseMultiScatter (color, avg) * max (OPBR_EPS, 1.0 - albedoV) *
		max (OPBR_EPS, 1.0 - OPBR_FujiiAlbedo (NdotL, roughness)) / max (OPBR_EPS, 1.0 - avg);
	return color * A * (1.0 + roughness * stinv) + multi;
}

vec3 OPBR_DiffuseAlbedo (float albedoV, float roughness, vec3 color)
{
	if (roughness <= 0.0) return color;
	float A = 1.0 / (1.0 + OPBR_FUJII_1 * roughness);
	return mix (OPBR_DiffuseMultiScatter (color, A * (1.0 + OPBR_FUJII_2 * roughness)), color, albedoV);
}

/* ---- Fuzz: Zeltner et al. sheen ---- */
float OPBR_SheenAlbedo (float x, float y)
{
	float s = y * (0.0206607 + 1.58491 * y) / (0.0379424 + y * (1.32227 + y));
	float m = y * (-0.193854 + y * (-1.14885 + y * (1.7932 - 0.95943 * y * y))) / (0.046391 + y);
	float o = y * (0.000654023 + (-0.0207818 + 0.119681 * y) * y) / (1.26264 + y * (-1.92021 + y));
	return clamp (exp (-0.5 * OPBR_Sqr ((x - m) / s)) / (s * sqrt (2.0 * OPBR_PI)) + o, 0.0, 1.0);
}

/* The LTC lobe: already includes the cosine and integrates to one. */
float OPBR_SheenLobe (vec3 L, vec3 V, vec3 N, float NdotV, float roughness)
{
	vec3 X = V - N * NdotV, Y;
	float lenSqr = dot (X, X);
	if (lenSqr > 1e-12) { X *= inversesqrt (lenSqr); Y = cross (N, X); }
	else OPBR_Basis (N, X, Y);
	vec3 w = vec3 (dot (X, L), dot (Y, L), dot (N, L));
	float x = NdotV, y = roughness;
	float aInv = (2.58126 * x + 0.813703 * y) * y / (1.0 + 0.310327 * x * x + 2.60994 * x * y);
	float bInv = sqrt (1.0 - x) * (y - 1.0) * y * y * y / (0.0000254053 + 1.71228 * x - 1.71506 * x * y + 1.34174 * y * y);
	vec3 wo = vec3 (aInv * w.x + bInv * w.z, aInv * w.y, w.z);
	return max (wo.z, 0.0) / OPBR_PI * OPBR_Sqr (aInv / max (dot (wo, wo), 1e-12));
}

/* ---- Surface preparation ---- */
/* N: shading normal of the base, Nc: of the coat. T is any vector not parallel
 * to N; it only matters for anisotropic roughness. */
OpenPBRSurface OpenPBR_Prepare (OpenPBRParams p, vec3 N, vec3 Nc, vec3 T, vec3 V)
{
	OpenPBRSurface s;
	s.V = V;
	/* A normal map can tilt N away from the viewer; keep it on the visible side. */
	float facing = dot (N, V);
	if (facing < 1e-3) N = normalize (N + V * (1e-3 - facing));
	s.N = N; s.Nc = dot (Nc, V) > 1e-3 ? Nc : N;
	s.NdotV = clamp (dot (s.N, V), 1e-3, 1.0);
	s.NcdotV = clamp (dot (s.Nc, V), 1e-3, 1.0);
	vec3 t = T - s.N * dot (T, s.N);
	if (dot (t, t) < 1e-8) OPBR_Basis (s.N, s.T, s.B);
	else { s.T = normalize (t); s.B = cross (s.N, s.T); }
	OPBR_Basis (s.Nc, s.Tc, s.Bc);
	s.Vt = vec3 (dot (V, s.T), dot (V, s.B), s.NdotV);
	s.Vc = vec3 (dot (V, s.Tc), dot (V, s.Bc), s.NcdotV);

	float coat = clamp (p.coat_weight, 0.0, 1.0);
	float metal = clamp (p.base_metalness, 0.0, 1.0);
	vec3 base = clamp (p.base_color, 0.0, 1.0) * clamp (p.base_weight, 0.0, 1.0);
	s.metalness = metal;
	/* The dielectric base is a mix of an opaque base and a sheet that scatters
	 * what enters it: part of that crosses, and the rest comes back out of the
	 * side it went in at, as diffuse reflection in the sheet's colour. A sheet
	 * that gave nothing back would be black on the side it is lit from. */
	float transmitted = clamp (p.transmission_weight, 0.0, 1.0);
	float crossing = transmitted * (0.5 + 0.5 * clamp (p.transmission_scatter_anisotropy, -1.0, 1.0));
	s.diffuse_color = mix (base, clamp (p.subsurface_color, 0.0, 1.0), clamp (p.subsurface_weight, 0.0, 1.0)) * (1.0 - transmitted) +
		clamp (p.transmission_color, 0.0, 1.0) * (transmitted - crossing);
	/* Subsurface scattering: part of the base's diffuse light goes below the
	 * surface, scatters there and comes out again, softened, and part of it
	 * out of the far side. The radius and its colour say how far each colour
	 * travels: a long red path and a short blue one, as skin has, bleeds red
	 * through. Half of what scatters crosses and half comes back, as a sheet's
	 * does, and the front gives up what crosses so the two sides still add up
	 * to what arrived. The anisotropy says how forward it scatters, which
	 * widens the bleed past the terminator. */
	float sss = clamp (p.subsurface_weight, 0.0, 1.0) * (1.0 - transmitted) * (1.0 - metal);
	vec3  sss_tint = clamp (p.subsurface_color, 0.0, 1.0) * clamp (clamp (p.subsurface_radius_scale, 0.0, 1.0) * max (p.subsurface_radius, 0.0), 0.0, 1.0);
	/* Light that crossed a solid comes out mostly near its silhouette, where
	 * the path through it is short; a thin-walled sheet has no such path and
	 * glows evenly. Both sides take the same share, so what the front gives up
	 * is what the far side returns, and a solid's middle keeps its albedo
	 * instead of going grey for a glow it never gets. */
	const float thin = clamp (p.geometry_thin_walled, 0.0, 1.0);
	const float edge = mix (1.0 - s.NdotV, 1.0, thin);
	/* What crosses is taken off the front, colour by colour, so the two sides
	 * add back up to the material's albedo. */
	s.diffuse_color = max (s.diffuse_color - 0.5 * sss * sss_tint * edge, 0.0);
	s.sss_wrap = sss * mix (0.35, 0.9, 0.5 + 0.5 * clamp (p.subsurface_scatter_anisotropy, -1.0, 1.0));
	s.diffuse_roughness = clamp (p.base_diffuse_roughness, 0.0, 1.0);
	s.metal_f0 = base; s.metal_f82 = clamp (p.specular_color, 0.0, 1.0);
	s.metal_weight = clamp (p.specular_weight, 0.0, 1.0);
	s.specular_tint = clamp (p.specular_color, 0.0, 1.0);

	/* Roughness: the coat's own roughness blurs what lies below it. */
	float coatRoughness = clamp (p.coat_roughness, 0.0, 1.0);
	float roughness = clamp (p.specular_roughness, 0.0, 1.0);
	float coated = pow (min (1.0, 2.0 * OPBR_Sqr (OPBR_Sqr (coatRoughness)) + OPBR_Sqr (OPBR_Sqr (roughness))), 0.25);
	s.alpha = OPBR_Alpha (mix (roughness, coated, coat), p.specular_roughness_anisotropy);
	s.coat_alpha = OPBR_Alpha (coatRoughness, p.coat_roughness_anisotropy);

	/* Index of refraction: relative to the coat when coated, then scaled so that
	 * specular_weight multiplies the normal-incidence reflectance. */
	float ior = max (p.specular_ior, 1.0), coatIor = max (p.coat_ior, 1.0);
	float ratio = ior / coatIor;
	float eta = mix (ior, ratio > 1.0 ? ratio : 1.0 / ratio, coat);
	float scaled = clamp (max (p.specular_weight, 0.0) * OPBR_IorToF0 (eta), 0.0, 0.99999);
	float e = (eta >= 1.0 ? 1.0 : -1.0) * sqrt (scaled);
	s.eta = (1.0 + e) / (1.0 - e);
	float f0 = OPBR_IorToF0 (s.eta);

	s.film_weight = clamp (p.thin_film_weight, 0.0, 1.0);
	s.film_thickness_nm = max (p.thin_film_thickness, 0.0) * 1000.0;
	s.film_ior = max (p.thin_film_ior, 1.0);

	/* Coat: absorption colour and the darkening from light trapped below it. */
	s.coat_weight = coat; s.coat_ior = coatIor; s.coat_f0 = OPBR_IorToF0 (coatIor);
	vec2 coatAB = OPBR_GGXAlbedoAB (s.NcdotV, max (s.coat_alpha.x, s.coat_alpha.y));
	s.coat_comp = OPBR_EnergyCompensation (coatAB, vec3 (s.coat_f0 + (1.0 - s.coat_f0) / 21.0)).x;
	float coatAlbedo = (s.coat_f0 * coatAB.x + coatAB.y) * s.coat_comp;
	float Kcoat = 1.0 - (1.0 - s.coat_f0) / (coatIor * coatIor);
	vec3 Ebase = mix (s.diffuse_color, base * s.metal_weight, metal);
	vec3 darkening = (1.0 - Kcoat) / (vec3 (1.0) - Ebase * Kcoat);
	s.under_coat = mix (vec3 (1.0), darkening, coat * clamp (p.coat_darkening, 0.0, 1.0)) *
		mix (vec3 (1.0), clamp (p.coat_color, 0.0, 1.0), coat) * (1.0 - coat * coatAlbedo);

	/* Fuzz. */
	float fuzz = clamp (p.fuzz_weight, 0.0, 1.0);
	s.fuzz_roughness = clamp (p.fuzz_roughness, 0.01, 1.0);
	float fuzzAlbedo = fuzz > 0.0 ? OPBR_SheenAlbedo (s.NdotV, s.fuzz_roughness) : 0.0;
	s.fuzz = clamp (p.fuzz_color, 0.0, 1.0) * (fuzz * fuzzAlbedo);
	s.under_fuzz = 1.0 - fuzz * fuzzAlbedo;

	/* Base specular albedos at V. */
	vec2 ab = OPBR_GGXAlbedoAB (s.NdotV, max (s.alpha.x, s.alpha.y));
	/* The fit assumes Schlick's grazing reflectance of one, which an index
	 * near one never reaches: specular_weight 0 must leave no specular albedo. */
	vec3 dielectricF0 = s.specular_tint * f0, dielectricF90 = s.specular_tint * min (1.0, 50.0 * f0);
	s.dielectric_comp = OPBR_EnergyCompensation (ab, dielectricF0 + (dielectricF90 - dielectricF0) / 21.0);
	vec3 dielectricAlbedo = (dielectricF0 * ab.x + dielectricF90 * ab.y) * s.dielectric_comp;
	s.metal_comp = OPBR_EnergyCompensation (ab, s.metal_f0 + (vec3 (1.0) - s.metal_f0) / 21.0);
	vec3 metalAlbedo = s.metal_weight * (s.metal_f0 * ab.x + vec3 (ab.y)) * s.metal_comp;
	s.under_specular = vec3 (1.0) - dielectricAlbedo;

	float diffuseAlbedoV = OPBR_FujiiAlbedo (s.NdotV, s.diffuse_roughness);
	vec3 below = s.under_coat * s.under_fuzz;
	s.ambient_diffuse = OPBR_DiffuseAlbedo (diffuseAlbedoV, s.diffuse_roughness, s.diffuse_color) *
		s.under_specular * (1.0 - metal) * below;
	s.ambient_specular = mix (dielectricAlbedo, metalAlbedo, metal) * below +
		vec3 (coat * coatAlbedo) * s.under_fuzz + s.fuzz;
	/* What the specular lobe, the coat and the fuzz let in also comes out. */
	s.transmission = clamp (p.transmission_color, 0.0, 1.0) * crossing * s.under_specular * (1.0 - metal) * below;
	s.subsurface = sss_tint * (0.5 * sss) * s.under_specular * (1.0 - metal) * below * edge;

	vec3 emission = max (p.emission_color, vec3 (0.0)) * max (p.emission_luminance, 0.0);
	float grazing = OPBR_Pow5 (1.0 - s.NcdotV);
	s.emission = mix (emission, emission * clamp (p.coat_color, 0.0, 1.0) * ((1.0 - s.coat_f0) * (1.0 - grazing)), coat);
	return s;
}

/* One light from direction L. Both results are PI * f * cos(theta), so that
 * multiplying by (perpendicular irradiance / PI) gives outgoing radiance. The
 * diffuse result omits the cosine when lambertCosine is false: the caller then
 * supplies its own (Quake's softened cosine). */
void OpenPBR_EvaluateLight (OpenPBRSurface s, vec3 L, bool lambertCosine, out vec3 diffuse, out vec3 specular)
{
	diffuse = vec3 (0.0); specular = vec3 (0.0);
	float NdotL = dot (s.N, L);
	vec3 below = s.under_coat * s.under_fuzz;
	/* A subsurface material's light bleeds a little past the terminator: that
	 * share of the diffuse takes a cosine widened by the scatter, normalised
	 * so the lit hemisphere still reflects exactly the albedo. */
	float wrapCos = s.sss_wrap > 0.0 ? max ((NdotL + s.sss_wrap) / (1.0 + 2.0 * s.sss_wrap), 0.0) : 0.0;
	float diffuseCos = lambertCosine ? mix (max (NdotL, 0.0), wrapCos, s.sss_wrap) : 1.0;
	if (s.metalness < 1.0 && diffuseCos > 0.0)
	{
		float LdotV = dot (L, s.V);
		vec3 d = OPBR_Diffuse (s.NdotV, max (NdotL, 1e-4), LdotV, s.diffuse_roughness, s.diffuse_color,
			s.diffuse_roughness > 0.0 ? OPBR_FujiiAlbedo (s.NdotV, s.diffuse_roughness) : 1.0);
		vec3 brdf = mix (d, s.diffuse_color, s.sss_wrap);
		diffuse = brdf * s.under_specular * below * ((1.0 - s.metalness) * diffuseCos);
	}
	if (NdotL > 0.0)
	{
		vec3 H = normalize (L + s.V);
		float VdotH = clamp (dot (s.V, H), 0.0, 1.0);
		vec3 Ht = vec3 (dot (H, s.T), dot (H, s.B), dot (H, s.N));
		vec3 Lt = vec3 (dot (L, s.T), dot (L, s.B), NdotL);
		float ggx = OPBR_GGX (Ht, s.Vt, Lt, s.alpha);
		vec3 Fd = vec3 (0.0), Fm = vec3 (0.0);
		if (s.metalness < 1.0)
		{
			Fd = vec3 (OPBR_FresnelDielectric (VdotH, s.eta));
			if (s.film_weight > 0.0)
			{
				float cosT = sqrt (max (1.0 - (1.0 - VdotH * VdotH) / (s.film_ior * s.film_ior), 0.0));
				vec3 film = OPBR_FresnelFilm (VdotH, s.film_ior, s.film_thickness_nm,
					vec3 (OPBR_FresnelDielectric (cosT, s.eta / s.film_ior)), vec3 (s.eta));
				Fd = mix (Fd, film, s.film_weight);
			}
			Fd *= s.specular_tint * s.dielectric_comp;
		}
		if (s.metalness > 0.0)
		{
			Fm = OPBR_FresnelF82 (VdotH, s.metal_f0, s.metal_f82);
			if (s.film_weight > 0.0)
			{
				float cosT = sqrt (max (1.0 - (1.0 - VdotH * VdotH) / (s.film_ior * s.film_ior), 0.0));
				vec3 film = OPBR_FresnelFilm (VdotH, s.film_ior, s.film_thickness_nm,
					OPBR_FresnelF82 (cosT, s.metal_f0, s.metal_f82), OPBR_F0ToIor (s.metal_f0));
				Fm = mix (Fm, film, s.film_weight);
			}
			Fm *= s.metal_weight * s.metal_comp;
		}
		specular = mix (Fd, Fm, s.metalness) * below * (ggx * NdotL * OPBR_PI);
		if (any (greaterThan (s.fuzz, vec3 (0.0))))
			specular += s.fuzz * (OPBR_SheenLobe (L, s.V, s.N, s.NdotV, s.fuzz_roughness) * OPBR_PI);
	}
	float NcdotL = dot (s.Nc, L);
	if (s.coat_weight > 0.0 && NcdotL > 0.0)
	{
		vec3 H = normalize (L + s.V);
		float ggx = OPBR_GGX (vec3 (dot (H, s.Tc), dot (H, s.Bc), dot (H, s.Nc)), s.Vc,
			vec3 (dot (L, s.Tc), dot (L, s.Bc), NcdotL), s.coat_alpha);
		float F = OPBR_FresnelDielectric (clamp (dot (s.V, H), 0.0, 1.0), s.coat_ior);
		specular += vec3 (s.coat_weight * F * s.coat_comp * s.under_fuzz * ggx * NcdotL * OPBR_PI);
	}
}
#endif
