/* A lens flare laid out: which squares a light makes, where and how bright. */
#include "flare_layout.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static flare_vertex_t out[FLARE_VERTICES + 6];

/* How bright a square is, and its middle. */
static float bright_of (const flare_vertex_t *square, float middle[2])
{
	middle[0] = (square[0].position[0] + square[2].position[0]) * 0.5f;
	middle[1] = (square[0].position[1] + square[2].position[1]) * 0.5f;
	return (float)square[0].color[3] / 255.0f * 4.0f;
}

int main (void)
{
	flare_source_t sun = {{0.4f, -0.5f}, 2.0f, {1.0f, 0.86f, 0.68f}, 0.25f};
	/* A strong light makes every part, each a square of two triangles. */
	memset (out, 0xee, sizeof (out));
	uint32_t made = Flare_Layout (&sun, 16.0f / 9.0f, 1.0f, 1.0f, out);
	assert (made == FLARE_VERTICES && out[FLARE_VERTICES].color[0] == 0xee);
	int	  kinds[6] = {0, 0, 0, 0, 0, 0}, across = 0, mirrored = 0, rows = 0;
	float middle[2];
	for (uint32_t i = 0; i < made; i += 6)
	{
		const int kind = (int)out[i].position[2];
		assert (kind >= 0 && kind < 6 && bright_of (&out[i], middle) > 0);
		++kinds[kind];
		for (int v = 0; v < 6; ++v)
		{
			assert ((int)out[i + v].position[2] == kind && fabsf (out[i + v].texcoord[0]) == 1 && fabsf (out[i + v].texcoord[1]) == 1);
			assert (isfinite (out[i + v].position[0] + out[i + v].position[1]));
		}
		const float wide = fabsf (out[i + 2].position[0] - out[i].position[0]) * 0.5f, high = fabsf (out[i + 2].position[1] - out[i].position[1]) * 0.5f;
		if (kind == FLARE_STREAK)
		{
			/* A line is far wider than it is high, and the widest goes right across the picture. */
			assert (wide > 8 * high && fabsf (middle[1] - sun.at[1]) < 0.1f);
			if (middle[0] - wide < -1 && middle[0] + wide > 1) ++across;
		}
		else if (kind == FLARE_BARS)
		{
			/* The row of blocks reaches both edges of the picture wherever the light is, is low, and is
			 * opposite the light: as far the other side of the middle of the picture. */
			assert (middle[0] - wide < -1 && middle[0] + wide > 1 && high < 0.25f);
			if (fabsf (middle[1] + sun.at[1]) < 1e-5f && fabsf (middle[0] + sun.at[0]) < 1e-5f) ++rows;
		}
		else
			/* Everything else is as wide as it is high on a screen that is wider than it is high. */
			assert (fabsf (wide * (16.0f / 9.0f) - high) < 1e-4f);
		/* The irises lie on the line from the light through the middle of the picture. */
		if (kind == FLARE_GHOST)
		{
			assert (fabsf (middle[0] * sun.at[1] - middle[1] * sun.at[0]) < 1e-4f);
			if (middle[0] * sun.at[0] < 0) ++mirrored;
		}
	}
	assert (kinds[FLARE_GLOW] == 1 && kinds[FLARE_STAR] == 1 && kinds[FLARE_STREAK] == 3 && kinds[FLARE_RING] == 2 && kinds[FLARE_GHOST] == 8 && kinds[FLARE_BARS] == 1);
	assert (across >= 1 && mirrored >= 4 && rows == 1);
	/* The glow and the rays are where the light is. */
	bright_of (&out[0], middle);
	assert ((int)out[0].position[2] == FLARE_GLOW && fabsf (middle[0] - sun.at[0]) < 1e-5f && fabsf (middle[1] - sun.at[1]) < 1e-5f);

	/* A faint light has fewer parts, and they are smaller and fainter. */
	flare_source_t torch = sun;
	torch.strength = 0.2f;
	static flare_vertex_t faint[FLARE_VERTICES];
	const uint32_t		  fewer = Flare_Layout (&torch, 16.0f / 9.0f, 1.0f, 1.0f, faint);
	assert (fewer > 0 && fewer < made && (int)faint[0].position[2] == FLARE_GLOW);
	float other[2];
	assert (bright_of (&faint[0], other) < bright_of (&out[0], middle));
	assert (fabsf (faint[2].position[1] - faint[0].position[1]) < fabsf (out[2].position[1] - out[0].position[1]));
	int faint_rows = 0;
	for (uint32_t i = 0; i < fewer; i += 6)
	{
		assert ((int)faint[i].position[2] != FLARE_RING);
		if ((int)faint[i].position[2] == FLARE_BARS) ++faint_rows;
	}
	assert (faint_rows == 1); /* its row of blocks it has, however faint */
	/* Half the amount is half as bright, with the same parts. */
	static flare_vertex_t half[FLARE_VERTICES];
	assert (Flare_Layout (&torch, 16.0f / 9.0f, 0.5f, 1.0f, half) <= fewer);
	assert (fabsf (bright_of (&half[0], other) - 0.5f * bright_of (&faint[0], middle)) < 0.02f);

	/* A light off the edge of the screen still flares into it, less the further off; well off, not at all. */
	flare_source_t off = sun;
	off.at[0] = 1.15f;
	const uint32_t near_edge = Flare_Layout (&off, 16.0f / 9.0f, 1.0f, 1.0f, faint);
	assert (near_edge > 0 && bright_of (&faint[0], other) < bright_of (&out[0], middle));
	off.at[0] = 1.4f;
	assert (Flare_Layout (&off, 16.0f / 9.0f, 1.0f, 1.0f, faint) == 0);
	/* No light, no flare; and no bad number makes one. */
	off = sun;
	off.strength = 0;
	assert (Flare_Layout (&off, 16.0f / 9.0f, 1.0f, 1.0f, faint) == 0);
	off.strength = NAN;
	assert (Flare_Layout (&off, 16.0f / 9.0f, 1.0f, 1.0f, faint) == 0);
	assert (Flare_Layout (&sun, 0, 1.0f, 1.0f, faint) == 0 && Flare_Layout (&sun, 16.0f / 9.0f, 0, 1.0f, faint) == 0 && Flare_Layout (NULL, 1, 1, 1, faint) == 0 && Flare_Layout (&sun, 1, 1, 1, NULL) == 0);
	assert (Flare_Layout (&sun, 16.0f / 9.0f, 1.0f, 0, faint) == 0 && Flare_Layout (&sun, 16.0f / 9.0f, 1.0f, NAN, faint) == 0);
	/* Through a lens that squeezes the picture to half its width, every part is twice as wide as it was and no higher:
	 * the glow is twice as wide as it is high, and the line through the light twice as long. */
	static flare_vertex_t wide[FLARE_VERTICES];
	assert (Flare_Layout (&sun, 16.0f / 9.0f, 1.0f, 2.0f, wide) == made);
	for (uint32_t i = 0; i < made; i += 6)
	{
		const int	kind = (int)out[i].position[2];
		const float was = fabsf (out[i + 2].position[0] - out[i].position[0]), is = fabsf (wide[i + 2].position[0] - wide[i].position[0]);
		assert ((int)wide[i].position[2] == kind && fabsf (wide[i + 2].position[1] - wide[i].position[1]) == fabsf (out[i + 2].position[1] - out[i].position[1]));
		assert (fabsf (is - 2 * was) < 1e-4f);
	}
	/* However strong, it is no more than the strongest there is. */
	off = sun;
	off.strength = 100;
	assert (Flare_Layout (&off, 16.0f / 9.0f, 1.0f, 1.0f, faint) == FLARE_VERTICES);
	assert (fabsf (faint[2].position[1] - faint[0].position[1]) < 2.0f);
	printf ("PASS: a strong light makes %u squares, a line right across the picture and %d irises beyond the middle; a faint one %u\n", made / 6, mirrored, fewer / 6);
	return 0;
}
