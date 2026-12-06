/* A lens flare, laid out. See flare_layout.h. */
#include "flare_layout.h"

#include <math.h>

/* One square: its middle and half its width and height on the screen. */
static flare_vertex_t *square (flare_vertex_t *out, int kind, float seed, float x, float y, float half_x, float half_y, const float tint[3], float bright)
{
	static const float corners[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
	if (!(bright > 0.004f)) return out;
	const float quarter = bright * 0.25f > 1 ? 1 : bright * 0.25f;
	for (int i = 0; i < 6; ++i, ++out)
	{
		out->position[0] = x + corners[i][0] * half_x;
		out->position[1] = y + corners[i][1] * half_y;
		out->position[2] = (float)kind + (seed - floorf (seed)) * 0.98f;
		out->texcoord[0] = corners[i][0];
		out->texcoord[1] = corners[i][1];
		for (int k = 0; k < 3; ++k)
			out->color[k] = (uint8_t)((tint[k] < 0 ? 0 : tint[k] > 1 ? 1 : tint[k]) * 255.0f + 0.5f);
		out->color[3] = (uint8_t)(quarter * 255.0f + 0.5f);
	}
	return out;
}

uint32_t Flare_Layout (const flare_source_t *source, float aspect, float amount, float squeeze, flare_vertex_t *out)
{
	if (!source || !out || !(aspect > 0) || !(amount > 0) || !(squeeze > 0) || !isfinite (squeeze) || !isfinite (source->at[0] + source->at[1] + source->strength)) return 0;
	/* A light off the edge of the screen still flares into it, less the further off it is. */
	const float off = fmaxf (fabsf (source->at[0]), fabsf (source->at[1])) - 1.0f;
	const float edge = off <= 0 ? 1 : 1 - off / 0.35f;
	float		s = source->strength * edge;
	if (!(s > 0.02f)) return 0;
	if (s > 2.5f) s = 2.5f;
	/* A lens that squeezes the picture sideways, whose picture is then drawn out again, draws its flares out with it:
	 * every part is so many times as wide as it would be, the lines and the row of blocks so many times as long. */
	const float stretch = squeeze < 0.25f ? 0.25f : squeeze > 4.0f ? 4.0f : squeeze;
	const float			 x = source->at[0], y = source->at[1], wide = stretch / aspect, seed = source->seed, b = amount;
	/* A faint light has its glow, its rays and its line, and little else: the rings and most of the irises are a strong light's. */
	const float strong = s <= 0.3f ? 0 : s >= 1.0f ? 1 : (s - 0.3f) / 0.7f;
	const float			*c = source->color;
	const flare_vertex_t *first = out;
	/* The light itself, and rays out of it. */
	out = square (out, FLARE_GLOW, seed, x, y, (0.10f + 0.22f * s) * wide, 0.10f + 0.22f * s, c, 0.9f * s * b);
	out = square (out, FLARE_STAR, seed, x, y, (0.30f + 0.25f * s) * wide, 0.30f + 0.25f * s, c, 0.5f * s * b);
	/* The line across the picture: mostly blue, whatever the light is; and two fainter beside it. */
	const float blue[3] = {c[0] * 0.25f + 0.22f, c[1] * 0.25f + 0.42f, c[2] * 0.25f + 0.75f};
	const float cyan[3] = {0.35f, 0.85f, 1.0f}, violet[3] = {0.65f, 0.4f, 1.0f};
	out = square (out, FLARE_STREAK, seed, x, y, (0.8f + 0.9f * s) * stretch, 0.035f + 0.02f * s, blue, 0.55f * s * b);
	out = square (out, FLARE_STREAK, seed + 0.31f, x, y + 0.035f, (0.5f + 0.5f * s) * stretch, 0.012f, cyan, 0.28f * s * b);
	out = square (out, FLARE_STREAK, seed + 0.67f, x, y - 0.05f, (0.35f + 0.4f * s) * stretch, 0.010f, violet, 0.2f * s * b);
	/* The row of blocks of light across the picture. It is not at the light's height but opposite it,
	 * as far the other side of the middle of the picture as the light is this side: a light high up
	 * has its row low down. Wide enough to reach both edges wherever the light is, and the colour of
	 * the light, paler. */
	const float cream[3] = {c[0] * 0.6f + 0.4f, c[1] * 0.6f + 0.4f, c[2] * 0.6f + 0.4f};
	out = square (out, FLARE_BARS, seed, -x, -y, 2.4f * (stretch > 1 ? stretch : 1), 0.085f + 0.055f * s, cream, 0.85f * s * b);
	/* A ring about the light. */
	out = square (out, FLARE_RING, seed, x, y, (0.33f + 0.1f * s) * wide, 0.33f + 0.1f * s, c, 0.22f * s * b * strong);
	/* The iris, thrown along the line from the light through the middle of the picture. */
	static const struct
	{
		float along, size, tint[3], bright;
	} ghosts[8] = {{-0.28f, 0.05f, {0.3f, 0.9f, 0.8f}, 0.30f}, {-0.55f, 0.11f, {0.9f, 0.3f, 0.8f}, 0.20f}, {-0.95f, 0.07f, {1.0f, 0.7f, 0.2f}, 0.26f},
		{-1.4f, 0.20f, {0.3f, 0.5f, 1.0f}, 0.14f},	   {0.35f, 0.035f, {0.4f, 1.0f, 0.5f}, 0.30f}, {0.62f, 0.08f, {0.6f, 0.4f, 1.0f}, 0.18f},
		{-0.12f, 0.03f, {1.0f, 1.0f, 1.0f}, 0.30f},	   {-1.9f, 0.30f, {1.0f, 0.5f, 0.25f}, 0.09f}};
	for (int i = 0; i < 8; ++i)
		out = square (out, FLARE_GHOST, seed + (float)i * 0.13f, x * ghosts[i].along, y * ghosts[i].along, ghosts[i].size * wide, ghosts[i].size, ghosts[i].tint,
			ghosts[i].bright * s * b * (i < 3 ? 0.4f + 0.6f * strong : strong));
	/* And a wide faint ring opposite it. */
	const float pale[3] = {c[0] * 0.5f + 0.3f, c[1] * 0.5f + 0.35f, c[2] * 0.5f + 0.5f};
	out = square (out, FLARE_RING, seed + 0.5f, -x, -y, 0.5f * wide, 0.5f, pale, 0.12f * s * b * strong);
	return (uint32_t)(out - first);
}
