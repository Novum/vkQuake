/* Smoke on a grid: that it rises, is stopped by what is solid, goes round
 * it, thins, and is kept only where there is some. */
#include "volume_sim.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CELL 8.0f

static bool under_a_ceiling (void *user, const float p[3])
{
	(void)user;
	return p[2] > 96;
}

static bool nowhere_to_go (void *user, const float p[3])
{
	(void)user;
	return fabsf (p[0]) > 40 || fabsf (p[1]) > 40 || fabsf (p[2]) > 40;
}

/* Everything is solid but a room below, a room above, and a doorway
 * between them off to one side. */
static bool two_rooms (void *user, const float p[3])
{
	(void)user;
	if (p[0] < -64 || p[0] > 64 || p[1] < -32 || p[1] > 32 || p[2] < 0 || p[2] > 160) return true;
	return p[2] > 72 && p[2] < 88 && p[0] < 32;
}

typedef struct
{
	double amount, middle[3], wide, top, in_solid, above;
} shape_t;

static shape_t shape_of (const volume_t *v, volume_solid_t solid, float above)
{
	shape_t s;
	memset (&s, 0, sizeof (s));
	s.top = -1e9;
	double sum = 0;
	for (int pass = 0; pass < 2; ++pass)
		for (uint32_t i = 0; i < Volume_BlockCount (v); ++i)
		{
			int32_t		 at[3];
			const float *thick;
			if (!Volume_Block (v, i, at, &thick, NULL)) continue;
			for (int c = 0; c < VOLUME_CELLS; ++c)
			{
				const float p[3] = {((float)(at[0] * 8 + (c & 7)) + 0.5f) * CELL, ((float)(at[1] * 8 + ((c >> 3) & 7)) + 0.5f) * CELL,
					((float)(at[2] * 8 + (c >> 6)) + 0.5f) * CELL};
				if (!pass)
				{
					sum += thick[c];
					for (int k = 0; k < 3; ++k)
						s.middle[k] += p[k] * thick[c];
					if (thick[c] > 0.02f && p[2] > s.top) s.top = p[2];
					if (solid && solid (NULL, p)) s.in_solid += thick[c];
					if (p[2] > above) s.above += thick[c];
				}
				else
					s.wide += thick[c] * ((p[0] - s.middle[0]) * (p[0] - s.middle[0]) + (p[1] - s.middle[1]) * (p[1] - s.middle[1]));
			}
			if (!pass && i + 1 == Volume_BlockCount (v) && sum > 0)
				for (int k = 0; k < 3; ++k)
					s.middle[k] /= sum;
		}
	s.wide = sum > 0 ? sqrt (s.wide / sum) : 0;
	s.amount = sum * CELL * CELL * CELL;
	s.above *= CELL * CELL * CELL;
	s.in_solid *= CELL * CELL * CELL;
	return s;
}

static volume_settings_t smoke (void)
{
	volume_settings_t s;
	memset (&s, 0, sizeof (s));
	s.cell = CELL;
	s.most = 512;
	s.rise = 300;
	s.cool = 1.5f;
	s.drag = 2;
	s.swirl = 1;
	s.rounds = 20;
	s.thin = 0.01f;
	s.keep = 1;
	s.fastest = 200;
	return s;
}

static void run (volume_t *v, float seconds)
{
	for (int step = 0; step < (int)(seconds * 30 + 0.5f); ++step)
		Volume_Step (v, 1.0f / 30);
}

int main (void)
{
	const float middle[3] = {4, 4, 4};
	/* Nothing is there until something is put there, and then it is where
	 * it was put: thickest at the middle, none past the edge. */
	{
		volume_settings_t s = smoke ();
		assert (!Volume_Create (NULL));
		s.cell = 0;
		assert (!Volume_Create (&s));
		s = smoke ();
		s.rise = 0;
		volume_t *v = Volume_Create (&s);
		assert (v && Volume_BlockCount (v) == 0 && Volume_Amount (v) == 0 && Volume_Thick (v, middle) == 0);
		assert (Volume_Emit (v, middle, 40, 1, 0, NULL, 0));
		assert (Volume_BlockCount (v) == 0); /* from the next step */
		Volume_Step (v, 1.0f / 30);
		const float edge[3] = {4 + 60, 4, 4};
		assert (Volume_BlockCount (v) == 8 && Volume_Thick (v, middle) > 0.8f && Volume_Thick (v, edge) == 0);
		/* A ball of radius 40 that thins to its edge holds about a quarter of what a full one would. */
		const double full = 4.0 / 3.0 * 3.14159265 * 40 * 40 * 40;
		assert (Volume_Amount (v) > 0.15 * full && Volume_Amount (v) < 0.35 * full);
		/* Cold and with no weight it stays where it is, and what it is going
		 * piles nothing up to speak of. */
		const shape_t before = shape_of (v, NULL, 1e9f);
		run (v, 2);
		const shape_t after = shape_of (v, NULL, 1e9f);
		assert (fabs (after.middle[2] - before.middle[2]) < 1 && fabs (after.amount - before.amount) < 0.02 * before.amount);
		/* No bad number gets in. */
		const float bad[3] = {NAN, 0, 0};
		assert (!Volume_Emit (v, bad, 40, 1, 0, NULL, 0) && !Volume_Emit (v, middle, 0, 1, 0, NULL, 0) && !Volume_Emit (v, middle, 40, INFINITY, 0, NULL, 0));
		Volume_Clear (v);
		assert (Volume_BlockCount (v) == 0 && Volume_Amount (v) == 0);
		Volume_Free (v);
		Volume_Free (NULL);
	}
	/* Warm, it rises, and the faster the warmer; heavy, it sinks. Blocks are
	 * made as it comes to them. */
	double rose = 0;
	{
		volume_settings_t s = smoke ();
		volume_t		 *v = Volume_Create (&s);
		Volume_Emit (v, middle, 40, 1, 1, NULL, 0);
		Volume_Step (v, 1.0f / 30);
		const uint32_t blocks = Volume_BlockCount (v);
		const shape_t  before = shape_of (v, NULL, 1e9f);
		run (v, 2);
		const shape_t after = shape_of (v, NULL, 1e9f);
		rose = after.middle[2] - before.middle[2];
		assert (rose > 25 && rose < 120 && Volume_BlockCount (v) > blocks);
		assert (fabs (after.middle[0] - before.middle[0]) < 2 && fabs (after.middle[1] - before.middle[1]) < 2);
		/* What it is going piles little up: far less than it did before the step saw to it. */
		assert (Volume_Piling (v) < 2.0f);
		Volume_Free (v);

		s.rise = 150;
		v = Volume_Create (&s);
		Volume_Emit (v, middle, 40, 1, 1, NULL, 0);
		Volume_Step (v, 1.0f / 30);
		run (v, 2);
		const double slower = shape_of (v, NULL, 1e9f).middle[2] - before.middle[2];
		assert (slower > 8 && slower < rose * 0.8);
		Volume_Free (v);

		s.rise = 0;
		s.weigh = 300;
		v = Volume_Create (&s);
		Volume_Emit (v, middle, 40, 1, 0, NULL, 0);
		Volume_Step (v, 1.0f / 30);
		run (v, 2);
		assert (shape_of (v, NULL, 1e9f).middle[2] < before.middle[2] - 25);
		Volume_Free (v);
	}
	/* Under a ceiling it stops, and goes along it: none of it is in the
	 * ceiling, and it is wider than it would have been in open air. */
	{
		volume_settings_t s = smoke ();
		volume_t		 *open = Volume_Create (&s);
		s.solid = under_a_ceiling;
		volume_t *v = Volume_Create (&s);
		Volume_Emit (open, middle, 40, 1, 1, NULL, 0);
		Volume_Emit (v, middle, 40, 1, 1, NULL, 0);
		run (open, 6);
		run (v, 6);
		const shape_t free_air = shape_of (open, NULL, 96), stopped = shape_of (v, under_a_ceiling, 96);
		assert (free_air.above > 0.1 * free_air.amount && free_air.top > 120);
		assert (stopped.in_solid == 0 && stopped.above == 0 && stopped.top < 96 && stopped.top > 80);
		assert (stopped.wide > free_air.wide * 1.25);
		printf ("under a ceiling %.0f wide at %.0f high, in open air %.0f wide and up to %.0f\n", stopped.wide, stopped.middle[2], free_air.wide, free_air.top);
		Volume_Free (open);
		Volume_Free (v);
	}
	/* Shut in on all sides, what there is stays: none is lost into the
	 * walls, however it is thrown about. */
	{
		volume_settings_t s = smoke ();
		s.solid = nowhere_to_go;
		volume_t *v = Volume_Create (&s);
		Volume_Emit (v, middle, 30, 1, 1, NULL, 80);
		Volume_Step (v, 1.0f / 30);
		const shape_t before = shape_of (v, nowhere_to_go, 1e9f);
		run (v, 4);
		const shape_t after = shape_of (v, nowhere_to_go, 1e9f);
		assert (after.in_solid == 0 && fabs (after.amount - before.amount) < 0.03 * before.amount);
		printf ("shut in, %.1f%% of it is there after four seconds\n", after.amount / before.amount * 100);
		Volume_Free (v);
	}
	/* It finds a way: from a room into the one above through a doorway that
	 * is not over it. */
	{
		volume_settings_t s = smoke ();
		s.solid = two_rooms;
		s.cool = 20;
		volume_t   *v = Volume_Create (&s);
		const float low[3] = {-30, 0, 30};
		for (int step = 0; step < 30 * 14; ++step)
		{
			if (step < 90) Volume_Emit (v, low, 20, 0.2f, 0.3f, NULL, 0);
			Volume_Step (v, 1.0f / 30);
		}
		const shape_t s2 = shape_of (v, two_rooms, 88);
		assert (s2.in_solid == 0 && s2.above > 0.1 * s2.amount);
		printf ("%.0f%% of what was let out in the room below is in the room above\n", s2.above / s2.amount * 100);
		Volume_Free (v);
	}
	/* It thins with time, to about a third in the time given. */
	{
		volume_settings_t s = smoke ();
		s.rise = 0;
		s.fade = 2;
		volume_t *v = Volume_Create (&s);
		Volume_Emit (v, middle, 40, 1, 0, NULL, 0);
		Volume_Step (v, 1.0f / 30);
		const double before = Volume_Amount (v);
		run (v, 2);
		const double left = Volume_Amount (v) / before;
		assert (left > 0.30 && left < 0.42);
		/* And when there is next to nothing its blocks are given up. */
		run (v, 14);
		assert (Volume_BlockCount (v) == 0);
		Volume_Free (v);
	}
	/* No more blocks than may be: what would go further is lost. */
	{
		volume_settings_t s = smoke ();
		s.most = 6;
		volume_t *v = Volume_Create (&s);
		Volume_Emit (v, middle, 40, 1, 1, NULL, 100);
		run (v, 3);
		assert (Volume_BlockCount (v) <= 6 && Volume_Amount (v) > 0);
		Volume_Free (v);
	}
	/* A volume of a size, all there, that comes round at its sides: what
	 * goes out one side comes in at the other, and none is lost at the top
	 * or the bottom. */
	{
		volume_settings_t s = smoke ();
		s.span[0] = s.span[1] = 4;
		s.span[2] = 2;
		s.round[0] = s.round[1] = true;
		s.whole = true;
		s.rise = 0;
		s.drag = 0;
		s.swirl = 0;
		volume_t *v = Volume_Create (&s);
		assert (v && Volume_BlockCount (v) == 32);
		const float at[3] = {230, 128, 64}, going[3] = {120, 0, 0};
		/* The whole of it is set going one way, with a puff in it near the far side. */
		for (float x = 16; x < 256; x += 32)
			for (float y = 16; y < 256; y += 32)
				for (float z = 16; z < 128; z += 32)
				{
					const float here[3] = {x, y, z};
					Volume_Emit (v, here, 46, 0, 0, going, 0);
				}
		Volume_Emit (v, at, 20, 1, 0, NULL, 0);
		Volume_Step (v, 1.0f / 30);
		const double before = Volume_Amount (v);
		const float	 near_side[3] = {20, 128, 64};
		assert (Volume_Thick (v, near_side) < 0.01f);
		run (v, 0.2f); /* overlapping, the puffs have it going as fast as anything may: 200 a second */
		assert (Volume_Thick (v, near_side) > 0.05f && Volume_Amount (v) > 0.85 * before && Volume_BlockCount (v) == 32);
		int32_t outside[3] = {0, 0, 2};
		assert (!Volume_BlockAt (v, outside, NULL, NULL));
		outside[2] = 1;
		outside[0] = 5; /* round to 1 */
		assert (Volume_BlockAt (v, outside, NULL, NULL));
		Volume_Clear (v);
		assert (Volume_BlockCount (v) == 32 && Volume_Amount (v) == 0);
		Volume_Free (v);
		s.span[2] = 0;
		assert (!Volume_Create (&s)); /* a whole one has an end on every axis */
	}
	/* Where it is warmest is told, for what is fire to be given a light: the block with the most warmth first,
	 * where the middle of that warmth is, and none for what is not warm enough. */
	{
		volume_settings_t s = smoke ();
		s.rise = 0;
		s.cool = 0;
		volume_t	 *v = Volume_Create (&s);
		volume_glow_t glows[4];
		assert (Volume_Glows (v, 0.9f, glows, 4) == 0 && Volume_Glows (NULL, 0.9f, glows, 4) == 0 && Volume_Glows (v, 0.9f, NULL, 4) == 0);
		const float hot[3] = {36, 36, 36}, hotter[3] = {300, 36, 36}, cool_at[3] = {36, 300, 36};
		Volume_Emit (v, hot, 20, 0.5f, 3, NULL, 0);
		Volume_Emit (v, hotter, 20, 0.5f, 6, NULL, 0);
		Volume_Emit (v, cool_at, 20, 0.5f, 0.5f, NULL, 0);
		Volume_Step (v, 1.0f / 30);
		const uint32_t count = Volume_Glows (v, 0.9f, glows, 4);
		assert (count == 2 && glows[0].heat > glows[1].heat && glows[1].heat > 0);
		assert (fabsf (glows[0].at[0] - 300) < 6 && fabsf (glows[0].at[1] - 36) < 6 && fabsf (glows[0].at[2] - 36) < 6);
		assert (fabsf (glows[1].at[0] - 36) < 6 && glows[0].warmest > glows[1].warmest && glows[1].warmest > 0.9f);
		/* With room for one there is the one with the most; and with a higher bar less of it counts. */
		volume_glow_t one[1], higher[4];
		assert (Volume_Glows (v, 0.9f, one, 1) == 1 && one[0].heat == glows[0].heat);
		assert (Volume_Glows (v, 2.0f, higher, 4) >= 1 && higher[0].heat < glows[0].heat);
		/* What is hot beyond a limit goes up no faster than what is at the limit. */
		Volume_Free (v);
		double rose[2];
		for (int limited = 0; limited < 2; ++limited)
		{
			s = smoke ();
			s.rise = 60; /* gently, so that neither comes to the fastest anything may go */
			s.hottest = limited ? 2.0f : 0.0f;
			v = Volume_Create (&s);
			Volume_Emit (v, middle, 40, 1, 8, NULL, 0);
			Volume_Step (v, 1.0f / 30);
			const double before = shape_of (v, NULL, 1e9f).middle[2];
			run (v, 0.5f);
			rose[limited] = shape_of (v, NULL, 1e9f).middle[2] - before;
			Volume_Free (v);
		}
		assert (rose[1] > 2 && rose[1] < 0.75 * rose[0]);
	}
	/* The same twice over comes out the same. */
	{
		volume_settings_t s = smoke ();
		double			  amounts[2];
		for (int again = 0; again < 2; ++again)
		{
			volume_t *v = Volume_Create (&s);
			Volume_Emit (v, middle, 40, 1, 1, NULL, 50);
			run (v, 3);
			amounts[again] = Volume_Amount (v) + Volume_Thick (v, middle);
			Volume_Free (v);
		}
		assert (amounts[0] == amounts[1]);
	}
	printf ("PASS: smoke rises %.0f units in two seconds, stops under a ceiling and goes along it, finds a doorway, thins, and keeps no block it has no use for\n", rose);
	return 0;
}
