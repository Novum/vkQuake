/* Split Radiance Cascades (r_radiance 2): shared definitions.
 * Freeman, Sannikov, Pitt-Francis, "Split Radiance Cascades: Real-Time
 * Global Illumination via Sparse Radiance Probes" (2026).
 *
 * Probes live in per-cascade hash tables and exist only next to visible
 * receivers. Rays start at receivers, not probes ("ray splitting"): a hit at
 * distance t lies in exactly one cascade interval (t_{n-1}, t_n]; cascades
 * below it receive a transparent interval and cascade n receives the hit
 * radiance. Cascades merge from the top, then cascade 0 is convolved into a
 * small octahedral irradiance map per probe, which receivers sample with
 * sparse trilinear weights. Stored radiance and irradiance are RGB9_E5
 * (shared-exponent, 32 bits); only the per-frame atomic sums are wider.
 *
 * Probe position keys are camera-relative cells of the probe's level of
 * detail (LOD), so they stay small: LOD L has spacing spacing0 * 2^L and
 * covers Chebyshev distances below lodDistance * 2^(L + 1).
 */
#ifndef RC_SPLIT_COMMON_GLSL
#define RC_SPLIT_COMMON_GLSL

const uint RC_SPLIT_CASCADES = 4u;
const uint RC_SPLIT_THETA0 = 4u;            /* base directions: 2*Theta x Theta = 32 */
const uint RC_SPLIT_LODS = 8u;
const uint RC_SPLIT_EMPTY = 0u;             /* hash key of a free slot */
const uint RC_SPLIT_NONE = 0xffffffffu;
const uint RC_SPLIT_INVALID_RADIANCE = 0xffffffffu; /* no deposits reached this direction */
const uint RC_SPLIT_IRRADIANCE_SIDE = 6u;   /* octahedral texels per side */
const float RC_SPLIT_PI = 3.14159265358979323846;

/* Directions in cascade n: (2 * Theta_n) x Theta_n with Theta_n = Theta0 * 2^n. */
uint RC_SplitTheta (uint cascade) { return RC_SPLIT_THETA0 << cascade; }
uint RC_SplitDirections (uint cascade) { uint t = RC_SplitTheta (cascade); return 2u * t * t; }

/* Algorithm 2: equal-area spherical mapping to [0,1]^2. */
vec2 RC_SplitEncodeDir (vec3 d)
{
	return vec2 (fract (atan (d.y, d.x) / (2.0 * RC_SPLIT_PI) + 1.0), clamp ((d.z + 1.0) * 0.5, 0.0, 1.0));
}
vec3 RC_SplitDecodeDir (vec2 uv)
{
	float phi = uv.x * 2.0 * RC_SPLIT_PI, z = uv.y * 2.0 - 1.0;
	float r = sqrt (max (0.0, 1.0 - z * z));
	return vec3 (r * cos (phi), r * sin (phi), z);
}
/* Nearest direction of cascade n, as u + v * (2 * Theta). Children of a
 * cascade n direction (u, v) in cascade n + 1 are (2u + i, 2v + j). */
uint RC_SplitDirectionIndex (vec3 d, uint cascade)
{
	uint theta = RC_SplitTheta (cascade);
	uvec2 cell = min (uvec2 (RC_SplitEncodeDir (d) * vec2 (2u * theta, theta)), uvec2 (2u * theta - 1u, theta - 1u));
	return cell.x + cell.y * 2u * theta;
}
vec3 RC_SplitDirection (uint index, uint cascade)
{
	uint theta = RC_SplitTheta (cascade);
	uvec2 cell = uvec2 (index % (2u * theta), index / (2u * theta));
	return RC_SplitDecodeDir ((vec2 (cell) + 0.5) / vec2 (2u * theta, theta));
}

/* Octahedral map of the unit sphere onto [0,1]^2. */
vec3 RC_SplitOctDecode (vec2 uv)
{
	vec2 e = uv * 2.0 - 1.0;
	vec3 v = vec3 (e, 1.0 - abs (e.x) - abs (e.y));
	if (v.z < 0.0) v.xy = (1.0 - abs (v.yx)) * vec2 (v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
	return normalize (v);
}
vec2 RC_SplitOctEncode (vec3 n)
{
	n /= abs (n.x) + abs (n.y) + abs (n.z);
	vec2 e = n.z >= 0.0 ? n.xy : (1.0 - abs (n.yx)) * vec2 (n.x >= 0.0 ? 1.0 : -1.0, n.y >= 0.0 ? 1.0 : -1.0);
	return e * 0.5 + 0.5;
}

/* R2 low-discrepancy sequence (Roberts 2018). */
vec2 RC_SplitR2 (uint index)
{
	return fract (vec2 (0.5) + vec2 (0.7548776662466927, 0.5698402909980532) * float (index));
}

/* RGB9_E5 with 9-bit mantissas and a shared 5-bit exponent (bias 15), the
 * layout of VK_FORMAT_E5B9G9R9_UFLOAT_PACK32. Negative and NaN inputs
 * encode as zero; values above the format's range clamp. */
uint RC_SplitPackRGB9E5 (vec3 rgb)
{
	const float maxValue = 65408.0; /* (511 / 512) * 2^16 */
	vec3 c = clamp (rgb, vec3 (0.0), vec3 (maxValue));
	c = mix (c, vec3 (0.0), isnan (rgb));
	float largest = max (c.r, max (c.g, c.b));
	int exponent = max (-16, int (floor (log2 (max (largest, 1e-30))))) + 16; /* biased, shared */
	exponent = clamp (exponent, 0, 31);
	float scale = exp2 (float (exponent - 15 - 9));
	if (uint (floor (largest / scale + 0.5)) == 512u) { exponent = min (exponent + 1, 31); scale *= 2.0; }
	uvec3 m = uvec3 (min (floor (c / scale + 0.5), vec3 (511.0)));
	return m.r | (m.g << 9) | (m.b << 18) | (uint (exponent) << 27);
}
vec3 RC_SplitUnpackRGB9E5 (uint packed)
{
	float scale = exp2 (float (int (packed >> 27) - 15 - 9));
	return vec3 (packed & 511u, (packed >> 9) & 511u, (packed >> 18) & 511u) * scale;
}

/* Frame parameters (push constants, radiance_split.c). */
struct RCSplitFrame
{
	vec4 camera_spacing;    /* camera position xyz, base probe spacing */
	vec4 lengths;           /* t0 in units of probe spacing, length scaling l, LOD reach in cells, ray start offset */
	uvec4 extent;           /* receiver width, height, ray stride, frame index */
};

/* LOD from Chebyshev distance to the camera (paper section 4.1). */
uint RC_SplitLod (RCSplitFrame f, vec3 position)
{
	vec3 d = abs (position - f.camera_spacing.xyz);
	float chebyshev = max (d.x, max (d.y, d.z));
	float reach = f.lengths.z * f.camera_spacing.w;
	return min (uint (max (floor (log2 (max (chebyshev, reach) / reach)), 0.0)), RC_SPLIT_LODS - 1u);
}
float RC_SplitSpacing (RCSplitFrame f, uint cascade, uint lod) { return f.camera_spacing.w * exp2 (float (cascade + lod)); }
/* Probes sit at cell centres of a grid offset by half a cell (paper Eq. 4). */
ivec3 RC_SplitCameraCell (RCSplitFrame f, float spacing) { return ivec3 (floor (f.camera_spacing.xyz / spacing)); }
ivec3 RC_SplitNearestCell (RCSplitFrame f, vec3 position, float spacing)
{
	return ivec3 (floor (position / spacing)) - RC_SplitCameraCell (f, spacing);
}
vec3 RC_SplitCellCenter (RCSplitFrame f, ivec3 cell, float spacing)
{
	return (vec3 (cell + RC_SplitCameraCell (f, spacing)) + 0.5) * spacing;
}
/* The point a surface's cascade 0 cell is chosen from, a little in front of
 * it. A wall of a map built on a grid can lie exactly on cell boundaries
 * (both are powers of two). There the depth noise in receiver positions,
 * which changes whenever the camera moves, would put neighbouring points of
 * the wall in the cells on either side by turns, and each frame's probes
 * would be other cells than the last's, without their history
 * (RC_SplitHistory). 7/24 of a cell keeps walls on whole or half units at
 * least a sixth of a unit from any boundary, at every LOD of a spacing of 4
 * or another power of two above it. */
vec3 RC_SplitCellPoint (RCSplitFrame f, vec3 position, vec3 normal, uint lod)
{
	return position + normal * ((7.0 / 24.0) * RC_SplitSpacing (f, 0u, lod));
}
/* 9 bits per axis (camera-relative cells within +-255) and 3 LOD bits; 0 is
 * reserved for empty slots. Out-of-range cells have no key. */
uint RC_SplitKey (ivec3 cell, uint lod)
{
	if (any (lessThan (cell, ivec3 (-255))) || any (greaterThan (cell, ivec3 (255)))) return RC_SPLIT_EMPTY;
	uvec3 u = uvec3 (cell + 256);
	return (u.x | (u.y << 9) | (u.z << 18) | (lod << 27)) + 1u;
}
ivec3 RC_SplitKeyCell (uint key) { uint k = key - 1u; return ivec3 (k & 511u, (k >> 9) & 511u, (k >> 18) & 511u) - 256; }
uint RC_SplitKeyLod (uint key) { return ((key - 1u) >> 27) & 7u; }
uint RC_SplitHash (uint key)
{
	key ^= key >> 16; key *= 0x7feb352du; key ^= key >> 15; key *= 0x846ca68bu; key ^= key >> 16;
	return key;
}
#endif
