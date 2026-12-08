/* What a cutout keeps, for collision: the same as Shaders/cutout.glsl keeps
 * up close. Checked against a plain copy of the shader's sums, at the
 * threshold, where the texture repeats, and for a box's outline: clear
 * exactly where no point of it is kept. */
#include "cutout_mask.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t seed = 12345;
static uint32_t Next (void)
{
	seed = seed * 1664525u + 1013904223u;
	return seed >> 8;
}
static float Unit (void)
{
	return (float)(Next () & 0xffff) / 65535.0f;
}

/* The shader, step by step: f = fract (uv * size - 0.5); the four texels
 * textureGather gives; mix (mix (w, z, f.x), mix (x, y, f.x), f.y). */
static float ShaderAlpha (const uint8_t *alpha, int width, int height, float u, float v)
{
	const float sx = u * (float)width - 0.5f, sy = v * (float)height - 0.5f;
	const float fx = sx - floorf (sx), fy = sy - floorf (sy);
	int			x0 = (int)floorf (sx), y0 = (int)floorf (sy);
	x0 = ((x0 % width) + width) % width;
	y0 = ((y0 % height) + height) % height;
	const int	x1 = (x0 + 1) % width, y1 = (y0 + 1) % height;
	const float w = alpha[y0 * width + x0] / 255.0f, z = alpha[y0 * width + x1] / 255.0f;
	const float x = alpha[y1 * width + x0] / 255.0f, y = alpha[y1 * width + x1] / 255.0f;
	const float upper = w + (z - w) * fx, lower = x + (y - x) * fx;
	return upper + (lower - upper) * fy;
}

/* The most alpha in a rectangle, by looking very closely. */
static float SampledMost (const uint8_t *alpha, int width, int height, float u0, float v0, float u1, float v1)
{
	float most = 0;
	for (int i = 0; i <= 64; ++i)
		for (int j = 0; j <= 64; ++j)
			most = fmaxf (most, ShaderAlpha (alpha, width, height, u0 + (u1 - u0) * i / 64.0f, v0 + (v1 - v0) * j / 64.0f));
	return most;
}

int main (void)
{
	/* A grate: 16 by 16, strands two texels wide every eight, the rest holes. */
	enum { W = 16, H = 16 };
	uint8_t grate[W * H];
	for (int y = 0; y < H; ++y)
		for (int x = 0; x < W; ++x)
			grate[y * W + x] = (x % 8 < 2 || y % 8 < 2) ? 255 : 0;
	cutout_mask_t *m = CutoutMask_Build (grate, 1, W, H);
	assert (m && CutoutMask_Width (m) == W && CutoutMask_Height (m) == H && CutoutMask_HasHoles (m) && CutoutMask_HasKept (m));
	/* A strand's middle is kept, a hole's middle is not, as one repeat over. */
	for (int repeat = -2; repeat <= 2; ++repeat)
	{
		assert (CutoutMask_Keeps (m, repeat + 1.0f / W, repeat + 5.0f / H));
		assert (!CutoutMask_Keeps (m, repeat + 5.0f / W, repeat + 5.0f / H));
	}
	/* The shader's sums, anywhere. */
	float worst = 0;
	for (int i = 0; i < 100000; ++i)
	{
		const float u = (Unit () - 0.5f) * 8, v = (Unit () - 0.5f) * 8;
		const float got = CutoutMask_Alpha (m, u, v), want = ShaderAlpha (grate, W, H, u, v);
		worst = fmaxf (worst, fabsf (got - want));
	}
	assert (worst < 1e-4f);
	/* The threshold: 170 of 255 is kept, 169 is not, as the shader's 0.666 has it. */
	{
		uint8_t		   flat[4] = {170, 170, 170, 169};
		cutout_mask_t *edge = CutoutMask_Build (flat, 1, 2, 2);
		assert (CutoutMask_Keeps (edge, 0.25f, 0.25f) && !CutoutMask_Keeps (edge, 0.75f, 0.75f));
		CutoutMask_Free (edge);
	}
	/* Texels' alpha as RGBA has it: every fourth byte. */
	{
		uint8_t rgba[W * H * 4];
		memset (rgba, 77, sizeof (rgba));
		for (int i = 0; i < W * H; ++i)
			rgba[i * 4 + 3] = grate[i];
		cutout_mask_t *same = CutoutMask_Build (rgba + 3, 4, W, H);
		for (int i = 0; i < 1000; ++i)
		{
			const float u = Unit () * 3, v = Unit () * 3;
			assert (CutoutMask_Keeps (same, u, v) == CutoutMask_Keeps (m, u, v));
		}
		CutoutMask_Free (same);
	}
	/* A box's outline: never clear where something in it is kept, and
	 * never held where nothing is. The close look steps an eighth of a texel
	 * at most, over which the blend moves by a quarter at most. */
	int clear = 0;
	for (int i = 0; i < 4000; ++i)
	{
		const float u0 = (Unit () - 0.5f) * 4, v0 = (Unit () - 0.5f) * 4;
		const float u1 = u0 + Unit () * 0.5f, v1 = v0 + Unit () * 0.5f;
		const bool	any = CutoutMask_KeepsAny (m, u0, v0, u1, v1);
		const float most = SampledMost (grate, W, H, u0, v0, u1, v1);
		if (!any)
		{
			assert (most < CUTOUT_MASK_KEEP);
			++clear;
		}
		else
			assert (most >= CUTOUT_MASK_KEEP - 0.25f);
	}
	assert (clear > 100);
	/* Up to where a strand's blend falls below the threshold, and no
	 * further: rows 0 and 1 are a strand, row 2 a hole, so between their
	 * centres (1 and 2, half a texel on) it is kept to a third of the way. */
	assert (!CutoutMask_KeepsAny (m, 3.5f / W, 1.9f / H, 5.5f / W, 5.5f / H));
	assert (CutoutMask_KeepsAny (m, 3.5f / W, 1.8f / H, 5.5f / W, 5.5f / H));
	/* Along an edge, away from its corners: a strand along x, met only by the
	 * rectangle's top edge where it crosses a column of centres. */
	{
		uint8_t dot[W * H];
		memset (dot, 0, sizeof (dot));
		dot[4 * W + 8] = 255;
		cutout_mask_t *one = CutoutMask_Build (dot, 1, W, H);
		/* The texel's centre is at (8.5, 4.5) texels; the box's top edge at
		 * y 4.2, from x 6 to 11: the blend there is 0.7 under the centre. */
		assert (CutoutMask_KeepsAny (one, 6.0f / W, 0.5f / H, 11.0f / W, 4.2f / H));
		assert (!CutoutMask_KeepsAny (one, 6.0f / W, 0.5f / H, 11.0f / W, 4.1f / H));
		/* At a corner only. */
		assert (CutoutMask_KeepsAny (one, 8.55f / W, 4.55f / H, 12.0f / W, 9.0f / H));
		assert (!CutoutMask_KeepsAny (one, 8.9f / W, 4.55f / H, 12.0f / W, 9.0f / H));
		CutoutMask_Free (one);
	}
	assert (!CutoutMask_KeepsAny (m, 3.5f / W, 3.5f / H, 5.5f / W, 5.5f / H));
	assert (!CutoutMask_KeepsAny (m, 1 + 3.5f / W, -2 + 3.5f / H, 1 + 5.5f / W, -2 + 5.5f / H));
	assert (CutoutMask_KeepsAny (m, 0.5f / W, 3.5f / H, 1.5f / W, 5.5f / H));
	assert (CutoutMask_KeepsAny (m, 3.5f / W, 3.5f / H, 3.5f / W + 1, 5.5f / H));
	assert (CutoutMask_KeepsAny (m, 0.9f, 0.9f, 1.1f, 1.1f)); /* across where it repeats, on the strand at 0 */
	/* Upside down is the same rectangle. */
	assert (CutoutMask_KeepsAny (m, 1.5f / W, 5.5f / H, 0.5f / W, 3.5f / H));
	/* A large picture is counted in blocks, so its answer may be yes a little
	 * further out; never no where something is kept. */
	{
		enum { BIG = 2048 };
		uint8_t *big = malloc ((size_t)BIG * BIG);
		assert (big);
		for (int y = 0; y < BIG; ++y)
			for (int x = 0; x < BIG; ++x)
				big[(size_t)y * BIG + x] = (x % 512 < 3 || y % 512 < 3) ? 255 : 0;
		cutout_mask_t *wide = CutoutMask_Build (big, 1, BIG, BIG);
		assert (wide);
		assert (!CutoutMask_KeepsAny (wide, 0.01f, 0.01f, 0.24f, 0.24f));
		assert (CutoutMask_KeepsAny (wide, 0.01f, 0.01f, 0.26f, 0.24f));
		assert (CutoutMask_Keeps (wide, 0.5f / BIG, 0.1f) && !CutoutMask_Keeps (wide, 0.1f, 0.1f));
		for (int i = 0; i < 2000; ++i)
		{
			const float u0 = Unit (), v0 = Unit (), u1 = u0 + Unit () * 0.1f, v1 = v0 + Unit () * 0.1f;
			if (!CutoutMask_KeepsAny (wide, u0, v0, u1, v1))
				for (int s = 0; s <= 32; ++s)
					assert (!CutoutMask_Keeps (wide, u0 + (u1 - u0) * s / 32, v0 + (v1 - v0) * s / 32));
		}
		CutoutMask_Free (wide);
		free (big);
	}
	/* All holes: nothing kept anywhere. All kept: no holes. */
	{
		uint8_t		   none[4] = {0, 0, 0, 0}, all[4] = {255, 255, 255, 255};
		cutout_mask_t *open = CutoutMask_Build (none, 1, 2, 2), *shut = CutoutMask_Build (all, 1, 2, 2);
		assert (!CutoutMask_HasKept (open) && CutoutMask_HasHoles (open) && !CutoutMask_Keeps (open, 0.3f, 0.3f) && !CutoutMask_KeepsAny (open, -5, -5, 5, 5));
		assert (CutoutMask_HasKept (shut) && !CutoutMask_HasHoles (shut) && CutoutMask_Keeps (shut, 0.3f, 0.3f));
		CutoutMask_Free (open);
		CutoutMask_Free (shut);
	}
	assert (!CutoutMask_Build (NULL, 1, 2, 2) && !CutoutMask_Build (grate, 1, 0, 2) && !CutoutMask_Build (grate, 0, 2, 2));
	assert (CutoutMask_Keeps (NULL, 0, 0) && CutoutMask_KeepsAny (NULL, 0, 0, 1, 1));
	assert (CutoutMask_KeepsAny (m, NAN, 0, 1, 1));
	CutoutMask_Free (m);
	CutoutMask_Free (NULL);
	printf ("PASS: a cutout keeps what its shader keeps (furthest off %.2g), and a box's outline is clear only where nothing in it is kept (%d of 4000 were)\n", worst,
			clear);
	return 0;
}
