/* A sky of clouds: that there is as much cloud as is asked for, that the
 * weather keeps it so, and that it is the same sky each time. */
#include "volume_clouds.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

static void count (void *user, const int32_t cell[3], float *thick, float *warm)
{
	/* Every cell of a sky is asked about once, and is within it. */
	assert (cell[0] >= 0 && cell[0] < CLOUDS_ACROSS && cell[1] >= 0 && cell[1] < CLOUDS_ACROSS && cell[2] >= 0 && cell[2] < CLOUDS_HIGH);
	++*(uint32_t *)user;
	*thick = cell[2] == 3 ? 1.0f : 0.0f;
	*warm = NAN; /* a bad number is nothing */
}

int main (void)
{
	/* A sky is all there from the start, with cloud in it: the more the more is asked for. */
	clouds_t *few = Clouds_Create (0.2f), *some = Clouds_Create (0.45f), *many = Clouds_Create (0.75f);
	assert (few && some && many);
	const float little = Clouds_Covered (few), half = Clouds_Covered (some), much = Clouds_Covered (many);
	assert (little < half && half < much && little < 0.2f && half > 0.3f && half < 0.6f && much > 0.7f);
	volume_t *volume = Clouds_Volume (some);
	assert (Volume_BlockCount (volume) == (CLOUDS_ACROSS / 8) * (CLOUDS_ACROSS / 8) * (CLOUDS_HIGH / 8));
	/* Its clouds are in the middle of its height: none on its underside or against its top. */
	for (float x = 4; x < CLOUDS_ACROSS; x += 9)
		for (float y = 4; y < CLOUDS_ACROSS; y += 9)
		{
			const float under[3] = {x, y, 0.5f}, over[3] = {x, y, CLOUDS_HIGH - 0.5f};
			assert (Volume_Thick (volume, under) < 0.02f && Volume_Thick (volume, over) < 0.02f);
		}
	/* The weather keeps it partly under cloud: clouds thin, and air comes up to make more. */
	const double began = Volume_Amount (volume);
	for (int step = 0; step < 40; ++step)
		Clouds_Step (some, 0.5f);
	const float	 after = Clouds_Covered (some);
	const double now = Volume_Amount (volume);
	assert (after > 0.15f && after < 0.7f && now > 0.5 * began && now < 2.0 * began);
	/* And they have moved: it is not the sky it began with. */
	clouds_t   *again = Clouds_Create (0.45f);
	double		moved = 0;
	uint32_t	looked = 0;
	for (float x = 4; x < CLOUDS_ACROSS; x += 7)
		for (float y = 4; y < CLOUDS_ACROSS; y += 7)
		{
			const float at[3] = {x, y, 12};
			moved += fabs (Volume_Thick (volume, at) - Volume_Thick (Clouds_Volume (again), at));
			++looked;
		}
	assert (moved / looked > 0.01);
	/* The same sky twice is the same sky. */
	for (int step = 0; step < 40; ++step)
		Clouds_Step (again, 0.5f);
	assert (Volume_Amount (Clouds_Volume (again)) == now && Clouds_Covered (again) == after);
	/* Asked for less, it comes to have less, over the minute or so a cloud lasts. */
	Clouds_Cover (some, 0.05f);
	for (int step = 0; step < 120; ++step)
		Clouds_Step (some, 0.5f);
	assert (Clouds_Covered (some) < after * 0.85f);
	/* Filling a volume asks about each cell once. */
	uint32_t asked = 0;
	Volume_Fill (Clouds_Volume (few), count, &asked);
	assert (asked == CLOUDS_ACROSS * CLOUDS_ACROSS * CLOUDS_HIGH);
	const float in[3] = {40.5f, 40.5f, 3.5f}, out[3] = {40.5f, 40.5f, 9.5f};
	assert (fabsf (Volume_Thick (Clouds_Volume (few), in) - 1.0f) < 1e-4f && Volume_Thick (Clouds_Volume (few), out) == 0 && Volume_Warm (Clouds_Volume (few), in) == 0);
	Clouds_Free (few);
	Clouds_Free (some);
	Clouds_Free (many);
	Clouds_Free (again);
	Clouds_Free (NULL);
	Clouds_Step (NULL, 1);
	assert (Clouds_Covered (NULL) == 0 && !Clouds_Volume (NULL));
	printf ("PASS: a sky begins with %.0f%% of it under cloud for 45 asked, has %.0f%% twenty seconds on, and less when less is asked for\n", half * 100, after * 100);
	return 0;
}
