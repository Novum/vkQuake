/* How fast a player may go for the wind it has, and how far it leans. */
#include "stance.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>

int main (void)
{
	const stance_speeds_t s = {170, 300, 215, 12, 16, 0.45f};
	/* Wind: twelve seconds of running spend it, sixteen of walking get it
	 * back, and standing still gets it back half as fast again. Running on
	 * the spot spends nothing. It is never under none or over all. */
	assert (fabsf (Stance_Wind (1, true, true, 6, &s) - 0.5f) < 1e-6f && Stance_Wind (0.2f, true, true, 6, &s) == 0);
	assert (fabsf (Stance_Wind (0, false, true, 4, &s) - 0.25f) < 1e-6f && fabsf (Stance_Wind (0, false, false, 4, &s) - 0.375f) < 1e-6f);
	assert (fabsf (Stance_Wind (0.5f, true, false, 4, &s) - 0.875f) < 1e-6f && Stance_Wind (0.9f, false, false, 100, &s) == 1);
	assert (Stance_Wind (0.4f, true, true, 0, &s) == 0.4f && Stance_Wind (0.4f, true, true, NAN, &s) == 0.4f && Stance_Wind (NAN, false, true, 0, &s) == 1);
	assert (Stance_Wind (7, true, true, 0, &s) == 1 && Stance_Wind (-3, true, true, 0, &s) == 0 && Stance_Wind (0.4f, true, true, 1, NULL) == 0.4f);
	{
		/* A wind that lasts for ever is never spent, and one with no time to come back in is back at once. */
		stance_speeds_t endless = s, quick = s;
		endless.lasts = 0;
		quick.recovers = 0;
		assert (Stance_Wind (0.3f, true, true, 5, &endless) == 1 && Stance_Wind (0.3f, false, true, 0.01f, &quick) == 1);
	}
	/* Speed: walking is walking whatever the wind. Running fresh is nearly
	 * the old game's pace, and stays so until two fifths of the wind is
	 * gone; from there it slows, and spent it is still faster than walking. */
	assert (Stance_Speed (1, false, false, &s) == 170 && Stance_Speed (0, false, false, &s) == 170);
	assert (Stance_Speed (1, true, false, &s) == 300 && Stance_Speed (0.6f, true, false, &s) == 300 && Stance_Speed (0.8f, true, false, &s) == 300);
	assert (Stance_Speed (0, true, false, &s) == 215 && fabsf (Stance_Speed (0.3f, true, false, &s) - 257.5f) < 1e-3f);
	float last = 300;
	for (int i = 60; i >= 0; --i)
	{
		const float speed = Stance_Speed ((float)i / 100, true, false, &s);
		assert (speed <= last && speed >= 215 && speed > 170);
		last = speed;
	}
	/* Crouched it goes at its share of a walk, and does not run. */
	assert (fabsf (Stance_Speed (1, false, true, &s) - 76.5f) < 1e-4f && Stance_Speed (1, true, true, &s) == Stance_Speed (0, false, true, &s));
	{
		/* No walking speed is no rule at all; a run or a tired pace slower than a walk is a walk. */
		stance_speeds_t none = s, slow = s;
		none.walk = 0;
		slow.run = 100;
		slow.tired = 50;
		assert (Stance_Speed (1, true, false, &none) == 0 && Stance_Speed (1, true, false, NULL) == 0 && Stance_Speed (0.2f, true, false, &slow) == 170);
		slow.run = 300;
		slow.tired = 400; /* tired is never faster than fresh */
		assert (Stance_Speed (0, true, false, &slow) == 300);
		slow.crouch = 0;
		assert (Stance_Speed (1, false, true, &slow) == 170);
	}
	/* Leaning goes toward what is wanted at a steady pace, each way on its
	 * own, and stops there; with no time to take it is there at once. */
	{
		float		lean[2] = {0, 0};
		const float want[2] = {1, -0.5f}, none[2] = {0, 0}, wild[2] = {9, NAN};
		Stance_Lean (lean, want, 0.05f, 0.2f);
		assert (fabsf (lean[0] - 0.25f) < 1e-6f && fabsf (lean[1] + 0.25f) < 1e-6f);
		Stance_Lean (lean, want, 0.05f, 0.2f);
		assert (fabsf (lean[0] - 0.5f) < 1e-6f && lean[1] == -0.5f);
		Stance_Lean (lean, want, 1, 0.2f);
		assert (lean[0] == 1 && lean[1] == -0.5f);
		Stance_Lean (lean, none, 0.1f, 0.2f);
		assert (fabsf (lean[0] - 0.5f) < 1e-6f && lean[1] == 0);
		Stance_Lean (lean, wild, 0, 0.2f);
		assert (fabsf (lean[0] - 0.5f) < 1e-6f);
		Stance_Lean (lean, wild, 1, 0);
		assert (lean[0] == 1 && lean[1] == 0);
		Stance_Lean (NULL, want, 1, 1);
		Stance_Lean (lean, NULL, 1, 1);
	}
	/* The mouse while leaning. Twelve degrees of it are a full lean. Moved
	 * slowly it leans, and turns nothing: to the right leans right, and
	 * down leans down. */
	{
		float want[2] = {0, 0}, pace = 0, aim[2];
		const float slowly[2] = {0.3f, 0.15f}; /* a sixtieth of a second of it: 20 degrees a second */
		for (int i = 0; i < 20; ++i)
		{
			Stance_LeanMouse (want, &pace, slowly, 1.0f / 60, 12, 45, 180, aim);
			assert (aim[0] == 0 && aim[1] == 0);
		}
		assert (fabsf (want[0] - 0.5f) < 1e-4f && fabsf (want[1] + 0.25f) < 1e-4f && pace > 15 && pace < 21);
		/* Leant as far as it goes, what more it is slowly moved is lost:
		 * it leans no further and turns nothing, either way. */
		for (int i = 0; i < 24; ++i)
		{
			Stance_LeanMouse (want, &pace, slowly, 1.0f / 60, 12, 45, 180, aim);
			assert (aim[0] == 0 && aim[1] == 0);
		}
		assert (want[0] == 1 && fabsf (want[1] + 0.55f) < 1e-4f);
		const float back[2] = {-0.3f, -0.6f};
		Stance_LeanMouse (want, &pace, back, 1.0f / 60, 12, 45, 180, aim);
		assert (fabsf (want[0] - 0.975f) < 1e-4f && aim[0] == 0 && aim[1] == 0);
		want[1] = 0.99f;
		pace = 20;
		Stance_LeanMouse (want, &pace, back, 1.0f / 60, 12, 45, 180, aim);
		assert (want[1] == 1 && aim[0] == 0 && aim[1] == 0);
		/* Moved quickly it aims and leans not at all: 6 degrees in a
		 * sixtieth of a second, kept up, is 360 a second. One quick frame
		 * after slow ones does not decide it. */
		want[0] = want[1] = 0;
		pace = 20;
		const float quickly[2] = {6, 0};
		Stance_LeanMouse (want, &pace, quickly, 1.0f / 60, 12, 45, 180, aim);
		assert (want[0] > 0.01f && aim[0] > 1 && aim[0] < 5.9f);
		for (int i = 0; i < 30; ++i)
			Stance_LeanMouse (want, &pace, quickly, 1.0f / 60, 12, 45, 180, aim);
		const float leant = want[0];
		Stance_LeanMouse (want, &pace, quickly, 1.0f / 60, 12, 45, 180, aim);
		assert (pace > 350 && want[0] == leant && leant < 0.6f && fabsf (aim[0] - 6) < 1e-4f && aim[1] == 0);
		/* Between slow and quick it is shared, and with room to lean all of it goes somewhere. */
		want[0] = want[1] = 0;
		pace = 112.5f;
		const float between[2] = {1.875f, 0}; /* 112.5 degrees a second: half way */
		Stance_LeanMouse (want, &pace, between, 1.0f / 60, 12, 45, 180, aim);
		assert (fabsf (aim[0] - 0.9375f) < 1e-3f && fabsf (want[0] * 12 + aim[0] - 1.875f) < 1e-4f);
		/* With no quick pace set it never aims, and with nothing to go on
		 * it does nothing. */
		want[0] = 0;
		pace = 500;
		Stance_LeanMouse (want, &pace, quickly, 1.0f / 60, 12, 45, 0, aim);
		assert (aim[0] == 0 && fabsf (want[0] - 0.5f) < 1e-4f);
		const float bad[2] = {NAN, 0};
		Stance_LeanMouse (want, &pace, bad, 1.0f / 60, 12, 45, 180, aim);
		assert (aim[0] == 0 && fabsf (want[0] - 0.5f) < 1e-4f);
		Stance_LeanMouse (NULL, &pace, quickly, 1, 12, 45, 180, aim);
		Stance_LeanMouse (want, NULL, quickly, 1, 12, 45, 180, aim);
		Stance_LeanMouse (want, &pace, quickly, 1, 12, 45, 180, NULL);
	}
	/* Turning owed to the view is paid out eased: of ten degrees owed, with
	 * an ease of 0.08 of a second, a sixtieth of a second pays under a
	 * fifth, each payment is smaller than the last, and all of it is paid
	 * in the end, to the last of it. */
	{
		float owed[2] = {10, -4}, pay[2], paid[2] = {0, 0}, last = 100;
		Stance_EaseAim (owed, 1.0f / 60, 0.08f, pay);
		assert (fabsf (pay[0] - 10 * (1 - expf (-1.0f / 60 / 0.08f))) < 1e-5f && pay[0] > 1.8f && pay[0] < 1.9f && fabsf (pay[1] + 0.4f * pay[0]) < 1e-5f);
		assert (fabsf (owed[0] + pay[0] - 10) < 1e-5f);
		paid[0] = pay[0];
		paid[1] = pay[1];
		int frames = 1;
		for (; frames < 400 && (owed[0] != 0 || owed[1] != 0); ++frames)
		{
			last = pay[0];
			Stance_EaseAim (owed, 1.0f / 60, 0.08f, pay);
			/* smaller each time, but for the last of it, which is paid whole */
			assert ((pay[0] <= last || owed[0] == 0) && pay[0] >= 0 && pay[1] <= 0);
			paid[0] += pay[0];
			paid[1] += pay[1];
		}
		assert (frames < 80 && fabsf (paid[0] - 10) < 1e-4f && fabsf (paid[1] + 4) < 1e-4f && owed[0] == 0 && owed[1] == 0);
		/* However the time is cut up, as much is paid in as long. */
		float once[2] = {10, 0}, twice[2] = {10, 0}, a[2], b[2];
		Stance_EaseAim (once, 0.05f, 0.08f, a);
		Stance_EaseAim (twice, 0.02f, 0.08f, b);
		Stance_EaseAim (twice, 0.03f, 0.08f, pay);
		assert (fabsf (a[0] - b[0] - pay[0]) < 1e-5f);
		/* With no ease it is all paid at once; with no time, none of it;
		 * and what is no number is no debt. */
		float all[2] = {3, -7};
		Stance_EaseAim (all, 1.0f / 60, 0, pay);
		assert (pay[0] == 3 && pay[1] == -7 && all[0] == 0 && all[1] == 0);
		all[0] = 5;
		Stance_EaseAim (all, 0, 0.08f, pay);
		assert (pay[0] == 0 && all[0] == 5);
		all[1] = NAN;
		Stance_EaseAim (all, 1, 0.08f, pay);
		assert (pay[1] == 0 && all[1] == 0 && pay[0] > 4.9f);
		Stance_EaseAim (NULL, 1, 0.08f, pay);
		Stance_EaseAim (all, 1, 0.08f, NULL);
	}
	/* Where a lean puts the eye: to the side along the player's right, up
	 * by one distance and down by another. */
	{
		const float right[3] = {0, -1, 0}, lean[2] = {0.5f, 1}, low[2] = {-1, -0.5f};
		float		offset[3];
		Stance_LeanOffset (lean, right, 16, 10, 14, offset);
		assert (offset[0] == 0 && offset[1] == -8 && offset[2] == 10);
		Stance_LeanOffset (low, right, 16, 10, 14, offset);
		assert (offset[0] == 0 && offset[1] == 16 && offset[2] == -7);
		Stance_LeanOffset (NULL, right, 16, 10, 14, offset);
		assert (offset[0] == 0 && offset[1] == 0 && offset[2] == 0);
	}
	puts ("PASS: a player's wind, pace and lean");
	return 0;
}
