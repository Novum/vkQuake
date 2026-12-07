/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The alpha test of cutout textures ('{' textures, fence materials). Every
 * pass that draws or prepasses such a surface asks here, so that they all cut
 * the same holes to the pixel.
 *
 * Where the texture is magnified, the four texels around the point are
 * blended by hand: textureGather does not filter, so the edge of a hole is a
 * smooth line through the texels even when textures are drawn unfiltered,
 * rather than steps the size of a texel. Further away the mipmapped alpha is
 * used as it is; its levels keep the share of texels that pass
 * (TEXPREF_ALPHATEST), so thin wires stay whole into the distance. */
#ifndef QUIVER_CUTOUT_GLSL
#define QUIVER_CUTOUT_GLSL

const float CUTOUT_KEEP = 0.666;

/* filtered is the alpha the caller already sampled at uv. */
float Cutout_Alpha (sampler2D tex, vec2 uv, float filtered)
{
	if (textureQueryLod (tex, uv).y > 0.0)
		return filtered;
	vec2 f = fract (uv * vec2 (textureSize (tex, 0)) - 0.5);
	/* x: (left, below), y: (right, below), z: (right, above), w: (left, above),
	 * where above is the lower row of texels. */
	vec4 a = textureGather (tex, uv, 3);
	return mix (mix (a.w, a.z, f.x), mix (a.x, a.y, f.x), f.y);
}

bool Cutout_Keep (sampler2D tex, vec2 uv, float filtered)
{
	return Cutout_Alpha (tex, uv, filtered) >= CUTOUT_KEEP;
}

#endif
