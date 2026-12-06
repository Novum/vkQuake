/* A sky of clouds. See volume_clouds.h. */
#include "volume_clouds.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NOISE 64 /* the noise the weather is read from is this many bytes a side */

struct clouds_s
{
	volume_t *volume;
	uint8_t	 *noise;
	uint32_t  seed;
	float	  cover;
	double	  age;	/* seconds it has been stepped */
	double	  owed; /* puffs of air it has not yet let in */
};

static float chance (clouds_t *clouds)
{
	clouds->seed = clouds->seed * 1664525u + 1013904223u;
	return (float)(clouds->seed >> 8) / 16777216.0f;
}

/* The noise at a place, counted in its bytes: it comes round on every side. */
static float noise_at (const clouds_t *clouds, float x, float y, float z)
{
	const float at[3] = {x, y, z};
	int			low[3], next[3];
	float		part[3];
	for (int axis = 0; axis < 3; ++axis)
	{
		const float down = floorf (at[axis]);
		part[axis] = at[axis] - down;
		low[axis] = (((int)down % NOISE) + NOISE) % NOISE;
		next[axis] = (low[axis] + 1) % NOISE;
	}
#define AT(i, j, k) ((float)clouds->noise[(i) + ((j) + (k) * NOISE) * NOISE] / 255.0f)
	const float bottom = (AT (low[0], low[1], low[2]) * (1 - part[0]) + AT (next[0], low[1], low[2]) * part[0]) * (1 - part[1]) +
						 (AT (low[0], next[1], low[2]) * (1 - part[0]) + AT (next[0], next[1], low[2]) * part[0]) * part[1];
	const float top = (AT (low[0], low[1], next[2]) * (1 - part[0]) + AT (next[0], low[1], next[2]) * part[0]) * (1 - part[1]) +
					  (AT (low[0], next[1], next[2]) * (1 - part[0]) + AT (next[0], next[1], next[2]) * part[0]) * part[1];
#undef AT
	return bottom * (1 - part[2]) + top * part[2];
}

static float smooth (float low, float high, float x)
{
	const float share = x <= low ? 0 : x >= high ? 1 : (x - low) / (high - low);
	return share * share * (3 - 2 * share);
}

/* Where the weather has air rise: the same places for a long while, drifting. */
static float weather (const clouds_t *clouds, float x, float y)
{
	return noise_at (clouds, x * (NOISE / (float)CLOUDS_ACROSS), y * (NOISE / (float)CLOUDS_ACROSS), 3.5f + (float)(clouds->age * 0.01));
}

/* The clouds a sky begins with: where the weather has them, flat underneath
 * and heaped on top. */
static void begin (void *user, const int32_t cell[3], float *thick, float *warm)
{
	const clouds_t *clouds = (const clouds_t *)user;
	const float		x = (float)cell[0] + 0.5f, y = (float)cell[1] + 0.5f, z = (float)cell[2] + 0.5f, high = z / CLOUDS_HIGH;
	const float		broad = weather (clouds, x, y), fine = noise_at (clouds, x, y, z * 2 + 11);
	/* More of the sky is under cloud the lower the bar is; it is higher toward the top, so that clouds are heaps. */
	const float bar = 0.47f + (0.5f - clouds->cover) * 0.5f + high * 0.22f;
	const float much = smooth (bar, bar + 0.1f, broad * 0.72f + fine * 0.28f + 0.04f);
	*thick = much * smooth (0.08f, 0.2f, high) * (1 - smooth (0.6f, 0.95f, high)) * 0.9f;
	*warm = 0;
}

clouds_t *Clouds_Create (float cover)
{
	clouds_t *clouds = (clouds_t *)calloc (1, sizeof (*clouds));
	if (!clouds) return NULL;
	volume_settings_t settings;
	memset (&settings, 0, sizeof (settings));
	settings.cell = 1;
	settings.span[0] = settings.span[1] = CLOUDS_ACROSS / VOLUME_BLOCK;
	settings.span[2] = CLOUDS_HIGH / VOLUME_BLOCK;
	settings.round[0] = settings.round[1] = true;
	settings.whole = true;
	settings.most = 1;
	settings.rise = 1.6f;
	settings.fade = 70;
	settings.cool = 5;
	settings.drag = 3;
	settings.swirl = 1.2f;
	settings.rounds = 12;
	settings.thin = 0.004f;
	settings.keep = 1;
	settings.fastest = 6;
	clouds->volume = Volume_Create (&settings);
	clouds->noise = (uint8_t *)malloc (NOISE * NOISE * NOISE);
	if (!clouds->volume || !clouds->noise)
	{
		Clouds_Free (clouds);
		return NULL;
	}
	Volume_Curls (clouds->noise, NOISE);
	clouds->seed = 0x2545f491u;
	clouds->cover = cover < 0 ? 0 : cover > 1 ? 1 : cover;
	Volume_Fill (clouds->volume, begin, clouds);
	return clouds;
}

void Clouds_Free (clouds_t *clouds)
{
	if (!clouds) return;
	Volume_Free (clouds->volume);
	free (clouds->noise);
	free (clouds);
}

void Clouds_Cover (clouds_t *clouds, float cover)
{
	if (clouds && isfinite (cover)) clouds->cover = cover < 0 ? 0 : cover > 1 ? 1 : cover;
}

volume_t *Clouds_Volume (clouds_t *clouds)
{
	return clouds ? clouds->volume : NULL;
}

void Clouds_Step (clouds_t *clouds, float seconds)
{
	if (!clouds || !(seconds > 0) || !isfinite (seconds)) return;
	/* Warm damp air comes up into the bottom of it where the weather has
	 * it rise: as much, over the time a cloud lasts, as keeps so much of
	 * the sky under cloud. */
	clouds->owed += (double)seconds * 12.0 * (double)clouds->cover;
	for (int tries = 0; clouds->owed >= 1 && tries < 256; ++tries)
	{
		const float x = chance (clouds) * CLOUDS_ACROSS, y = chance (clouds) * CLOUDS_ACROSS;
		if (weather (clouds, x, y) < 0.5f + (0.5f - clouds->cover) * 0.3f) continue;
		const float at[3] = {x, y, 5.0f + chance (clouds) * 4.0f}, radius = 4.0f + chance (clouds) * 3.5f;
		Volume_Emit (clouds->volume, at, radius, 0.42f, 0.8f, NULL, 0.4f);
		clouds->owed -= 1;
	}
	Volume_Step (clouds->volume, seconds);
	clouds->age += seconds;
}

float Clouds_Covered (const clouds_t *clouds)
{
	if (!clouds) return 0;
	uint32_t covered = 0;
	for (int by = 0; by < CLOUDS_ACROSS / VOLUME_BLOCK; ++by)
		for (int bx = 0; bx < CLOUDS_ACROSS / VOLUME_BLOCK; ++bx)
		{
			float over[VOLUME_BLOCK * VOLUME_BLOCK];
			memset (over, 0, sizeof (over));
			for (int bz = 0; bz < CLOUDS_HIGH / VOLUME_BLOCK; ++bz)
			{
				const int32_t at[3] = {bx, by, bz};
				const float	 *thick;
				if (!Volume_BlockAt (clouds->volume, at, &thick, NULL)) continue;
				for (int c = 0; c < VOLUME_CELLS; ++c)
					over[c & 63] += thick[c];
			}
			for (int i = 0; i < VOLUME_BLOCK * VOLUME_BLOCK; ++i)
				if (over[i] > 1.5f) ++covered;
		}
	return (float)covered / (float)(CLOUDS_ACROSS * CLOUDS_ACROSS);
}
