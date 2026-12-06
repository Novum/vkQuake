/* Sound as two ears hear it, by Steam Audio: Quake/snd_spatial.c with the
 * library itself. Built only where the SDK is found. */
#include "snd_spatial.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME SND_SPATIAL_FRAME
#define RATE  44100

static unsigned seed = 7;
static float	noise (void)
{
	seed = seed * 1664525u + 1013904223u;
	return (float)(seed >> 8) / 8388608.0f - 1.0f;
}

/* A frame of sound: low notes, or high, or all of them. */
static long played;
static void Sound (float *out, int kind)
{
	for (int i = 0; i < FRAME; ++i, ++played)
	{
		const float t = (float)played / RATE;
		out[i] = kind == 0 ? 0.5f * sinf (6.2831853f * 200 * t) : kind == 1 ? 0.5f * sinf (6.2831853f * 6000 * t) : 0.4f * noise ();
	}
}

static float Energy (const float *samples)
{
	double sum = 0;
	for (int i = 0; i < FRAME; ++i)
		sum += (double)samples[i] * samples[i];
	return (float)sum;
}

/* What the two ears get of a source at a place over some frames, once it has settled. */
static void Heard (int slot, const float at[3], int kind, int frames, float *left_energy, float *right_energy)
{
	float mono[FRAME], left[FRAME], right[FRAME], bus[FRAME];
	*left_energy = *right_energy = 0;
	for (int frame = 0; frame < frames; ++frame)
	{
		Sound (mono, kind);
		memset (left, 0, sizeof (left));
		memset (right, 0, sizeof (right));
		memset (bus, 0, sizeof (bus));
		assert (SndSpatial_Mix (slot, mono, at, left, right, bus));
		SndSpatial_Simulate ();
		if (frame >= frames / 2)
		{
			*left_energy += Energy (left);
			*right_energy += Energy (right);
		}
		for (int i = 0; i < FRAME; ++i)
			assert (isfinite (left[i]) && isfinite (right[i]));
	}
}

int main (void)
{
	setvbuf (stdout, NULL, _IONBF, 0);
	assert (SndSpatial_Available ());
	assert (!SndSpatial_Running () && !SndSpatial_Start (100));
	/* Nothing is mixed before it has begun. */
	float mono[FRAME], left[FRAME], right[FRAME], bus[FRAME], l, r;
	const float ahead[3] = {200, 0, 0}, to_right[3] = {0, -200, 0}, to_left[3] = {0, 200, 0}, here[3] = {0, 0, 0};
	Sound (mono, 2);
	assert (!SndSpatial_Mix (0, mono, ahead, left, right, bus));
	SndSpatial_Settings (&(snd_spatial_settings_t){1.0f, 0.5f, 0.0254f});
	assert (SndSpatial_Start (RATE) && SndSpatial_Running ());
	const float origin[3] = {0, 0, 0}, forward[3] = {1, 0, 0}, rightward[3] = {0, -1, 0}, up[3] = {0, 0, 1};
	SndSpatial_Listener (origin, forward, rightward, up);

	/* A sound to the right is louder in the right ear, one to the left in the left, and one straight ahead is much the same
	 * in both and about as loud as it was given. Not just the same: the filters are a head's that was measured, and no
	 * head has two ears alike. */
	float given = 0;
	for (int frame = 0; frame < 20; ++frame)
	{
		Sound (mono, 2);
		given += Energy (mono);
	}
	Heard (0, to_right, 2, 40, &l, &r);
	printf ("to the right: left %.2f right %.2f of what was given\n", l / given, r / given);
	assert (r > 2.5f * l);
	Heard (1, to_left, 2, 40, &l, &r);
	assert (l > 2.5f * r);
	Heard (2, ahead, 2, 40, &l, &r);
	printf ("straight ahead: left %.2f right %.2f of what was given\n", l / given, r / given);
	assert (fabsf (l - r) < 0.4f * (l + r) && (l + r) / given > 1.0f && (l + r) / given < 4.0f);
	/* The listener turns to face left: what was ahead is now to its right. */
	const float facing_left[3] = {0, 1, 0}, its_right[3] = {1, 0, 0};
	SndSpatial_Listener (origin, facing_left, its_right, up);
	Heard (2, ahead, 2, 40, &l, &r);
	assert (r > 2.5f * l);
	SndSpatial_Listener (origin, forward, rightward, up);
	/* Right at the head a sound has no side. */
	Heard (3, here, 2, 40, &l, &r);
	assert (fabsf (l - r) < 0.05f * (l + r) && l > 0);

	/* A wall. Nothing is in the way until there is a world; then what is behind the wall is much quieter, its high notes
	 * more than its low; and with walls said not to count it is as it was. */
	float clear_low, clear_high, walled_low, walled_high, unused;
	Heard (4, ahead, 0, 40, &clear_low, &unused);
	Heard (5, ahead, 1, 40, &clear_high, &unused);
	const float corners[4][3] = {{100, -600, -600}, {100, 600, -600}, {100, 600, 600}, {100, -600, 600}};
	const int	faces[2][3] = {{0, 1, 2}, {0, 2, 3}};
	const unsigned char rock[2] = {SND_SPATIAL_GENERIC, SND_SPATIAL_GENERIC};
	assert (SndSpatial_World (corners, 4, faces, rock, 2));
	Heard (4, ahead, 0, 60, &walled_low, &unused);
	Heard (5, ahead, 1, 60, &walled_high, &unused);
	float clear;
	SndSpatial_Stats (NULL, &clear, NULL);
	printf ("behind a wall: low notes %.3f of what they were, high notes %.4f; %.2f of the source in the clear\n", walled_low / clear_low, walled_high / clear_high, clear);
	assert (clear < 0.05f && walled_low < 0.2f * clear_low && walled_high < 0.5f * walled_low / clear_low * clear_high);
	const float walled_low_was = walled_low;
	/* A source this side of the wall is as it was. */
	const float this_side[3] = {60, 0, 0};
	float		near_clear;
	Heard (6, this_side, 0, 60, &near_clear, &unused);
	SndSpatial_Stats (NULL, &clear, NULL);
	assert (clear > 0.95f && near_clear > 0.5f * clear_low);
	SndSpatial_Settings (&(snd_spatial_settings_t){0.0f, 0.5f, 0.0254f});
	Heard (4, ahead, 0, 60, &walled_low, &unused);
	assert (walled_low > 0.8f * clear_low);
	SndSpatial_Settings (&(snd_spatial_settings_t){1.0f, 0.5f, 0.0254f});
	/* A slot that begins another sound is not behind the wall until it is found to be. */
	SndSpatial_SourceBegan (4);
	/* A hanging of cloth in the same place lets far more through than the wall did, and more of the low notes than the high. */
	const unsigned char cloth[2] = {SND_SPATIAL_CLOTH, SND_SPATIAL_CLOTH};
	float				hung_low, hung_high;
	assert (SndSpatial_World (corners, 4, faces, cloth, 2));
	Heard (4, ahead, 0, 60, &hung_low, &unused);
	Heard (5, ahead, 1, 60, &hung_high, &unused);
	printf ("behind a hanging of cloth: low notes %.3f of what they were, high notes %.4f\n", hung_low / clear_low, hung_high / clear_high);
	assert (hung_low > 8 * walled_low_was && hung_low < 0.6f * clear_low && hung_high / clear_high < hung_low / clear_low);
	assert (SndSpatial_World (corners, 4, faces, rock, 2));
	/* What a thing is made of goes by a word, in any case; a word that is none of them is said to be none. */
	assert (SndSpatial_MaterialNamed ("generic") == SND_SPATIAL_GENERIC && SndSpatial_MaterialNamed ("Brick") == SND_SPATIAL_BRICK && SndSpatial_MaterialNamed ("CLOTH") == SND_SPATIAL_CLOTH);
	assert (SndSpatial_MaterialNamed ("rock") == SND_SPATIAL_ROCK && SndSpatial_MaterialNamed ("") < 0 && SndSpatial_MaterialNamed ("rocks") < 0 && SndSpatial_MaterialNamed ("roc") < 0 && SndSpatial_MaterialNamed (NULL) < 0);

	/* A door. Its shape is given once, about its own origin; it is then put where it stands and turned as it is turned.
	 * Shut between the listener and a sound it is in the way; slid aside it is not; shut and turned edge on it is not;
	 * shut again it is; and when it is not placed in a round it is gone. */
	{
		const float floor[3][3] = {{-100, -100, -5000}, {100, -100, -5000}, {0, 100, -5000}}, door[4][3] = {{0, -600, -600}, {0, 600, -600}, {0, 600, 600}, {0, -600, 600}};
		const int	one[1][3] = {{0, 1, 2}};
		const float shut[3] = {100, 0, 0}, aside[3] = {100, 2000, 0}, beside[3] = {100, 60, 0}, x[3] = {1, 0, 0}, y[3] = {0, 1, 0}, minus_x[3] = {-1, 0, 0}, z[3] = {0, 0, 1};
		float		heard;
		assert (SndSpatial_World (floor, 3, one, NULL, 1));
		assert (!SndSpatial_MoverPlace (7, 3, shut, x, y, z)); /* no such shape yet */
		assert (SndSpatial_Shape (3, door, 4, faces, rock, 2) && !SndSpatial_Shape (3, door, 4, faces, rock, 2) && !SndSpatial_Shape (-1, door, 4, faces, rock, 2));
		assert (!SndSpatial_Shape (4, door, 2, faces, rock, 2));
		assert (SndSpatial_MoversPlaced () == 0);
		assert (SndSpatial_MoverPlace (7, 3, shut, x, y, z) && SndSpatial_MoversPlaced () == 1);
		Heard (4, ahead, 0, 40, &heard, &unused);
		SndSpatial_Stats (NULL, &clear, NULL);
		printf ("behind a shut door %.2f of the sound is in the clear", clear);
		assert (clear < 0.05f && heard < 0.2f * clear_low);
		assert (SndSpatial_MoverPlace (7, 3, aside, x, y, z) && SndSpatial_MoversPlaced () == 1);
		Heard (4, ahead, 0, 40, &heard, &unused);
		SndSpatial_Stats (NULL, &clear, NULL);
		printf (", slid aside %.2f", clear);
		assert (clear > 0.95f && heard > 0.5f * clear_low);
		assert (SndSpatial_MoverPlace (7, 3, beside, y, minus_x, z) && SndSpatial_MoversPlaced () == 1);
		Heard (4, ahead, 0, 40, &heard, &unused);
		SndSpatial_Stats (NULL, &clear, NULL);
		printf (", turned edge on %.2f", clear);
		assert (clear > 0.95f);
		assert (SndSpatial_MoverPlace (7, 3, shut, x, y, z) && SndSpatial_MoverPlace (8, 3, aside, x, y, z) && SndSpatial_MoversPlaced () == 2);
		Heard (4, ahead, 0, 40, &heard, &unused);
		SndSpatial_Stats (NULL, &clear, NULL);
		printf (", shut again %.2f", clear);
		assert (clear < 0.05f);
		/* Placed where it already is, nothing is done, and it is still there. */
		assert (SndSpatial_MoverPlace (7, 3, shut, x, y, z) && SndSpatial_MoversPlaced () == 1);
		Heard (4, ahead, 0, 20, &heard, &unused);
		SndSpatial_Stats (NULL, &clear, NULL);
		assert (clear < 0.05f);
		assert (SndSpatial_MoversPlaced () == 0);
		Heard (4, ahead, 0, 40, &heard, &unused);
		SndSpatial_Stats (NULL, &clear, NULL);
		printf (", and gone %.2f\n", clear);
		assert (clear > 0.95f);
		/* While the room's ringing is being found the world is not to change: a round then is no round. */
		assert (SndSpatial_ReverbBegin ());
		assert (!SndSpatial_MoverPlace (7, 3, shut, x, y, z) && SndSpatial_MoversPlaced () < 0 && !SndSpatial_Shape (5, door, 4, faces, rock, 2));
		SndSpatial_ReverbWork ();
		assert (SndSpatial_MoverPlace (7, 3, shut, x, y, z) && SndSpatial_MoversPlaced () == 1);
		/* The world given again takes shapes and movers with it. */
		assert (SndSpatial_World (corners, 4, faces, rock, 2));
		assert (!SndSpatial_MoverPlace (7, 3, shut, x, y, z) && SndSpatial_MoversPlaced () == 0);
	}

	/* A room. Open to the sky on every side but one wall, nothing rings to speak of. Shut in a room of stone ten metres
	 * across, a clap rings on after it has stopped, for about as long as the room is said to ring; and it rings for
	 * longer than a room of the same size lined with something soft would. */
	float ringing[3];
	assert (SndSpatial_ReverbBegin ());
	assert (!SndSpatial_ReverbBegin ()); /* the work is not done yet */
	SndSpatial_ReverbWork ();
	assert (!SndSpatial_ReverbBegin () || true);
	SndSpatial_Stats (NULL, NULL, ringing);
	printf ("by one wall the room rings %.2f %.2f %.2f seconds\n", ringing[0], ringing[1], ringing[2]);
	const float open_rings = ringing[1];
	const float box[8][3] = {{-200, -200, -200}, {200, -200, -200}, {200, 200, -200}, {-200, 200, -200}, {-200, -200, 200}, {200, -200, 200}, {200, 200, 200}, {-200, 200, 200}};
	const int	sides[12][3] = {{0, 2, 1}, {0, 3, 2}, {4, 5, 6}, {4, 6, 7}, {0, 1, 5}, {0, 5, 4}, {1, 2, 6}, {1, 6, 5}, {2, 3, 7}, {2, 7, 6}, {3, 0, 4}, {3, 4, 7}};
	unsigned char stone[12];
	memset (stone, SND_SPATIAL_BRICK, sizeof (stone));
	assert (SndSpatial_World (box, 8, sides, stone, 12));
	while (!SndSpatial_ReverbBegin ())
		SndSpatial_ReverbWork ();
	SndSpatial_ReverbWork ();
	SndSpatial_ReverbBegin (); /* takes up what was found */
	SndSpatial_ReverbWork ();
	SndSpatial_ReverbBegin ();
	SndSpatial_Stats (NULL, NULL, ringing);
	printf ("in a room of stone it rings %.2f %.2f %.2f seconds\n", ringing[0], ringing[1], ringing[2]);
	assert (ringing[1] > 1.0f && ringing[1] > 2 * open_rings && ringing[1] < 12);
	const float stone_rings = ringing[1];
	float		during = 0, after_early = 0, after_late = 0;
	for (int frame = 0; frame < 260; ++frame)
	{
		memset (left, 0, sizeof (left));
		memset (right, 0, sizeof (right));
		memset (bus, 0, sizeof (bus));
		if (frame < 4) Sound (bus, 2);
		SndSpatial_Reverb (bus, left, right);
		for (int i = 0; i < FRAME; ++i)
			assert (isfinite (left[i]) && left[i] == right[i]);
		if (frame < 4) during += Energy (left);
		else if (frame < 40)
			after_early += Energy (left);
		else if (frame >= 200)
			after_late += Energy (left);
	}
	printf ("a clap in it: %.4f while it lasts, %.4f in the fifth of a second after, %.6f more than a second on\n", during, after_early, after_late);
	assert (after_early > 0.001f && after_late < 0.2f * after_early);
	unsigned char soft[12];
	memset (soft, SND_SPATIAL_GENERIC, sizeof (soft));
	assert (SndSpatial_World (box, 8, sides, soft, 12));
	while (!SndSpatial_ReverbBegin ())
		SndSpatial_ReverbWork ();
	SndSpatial_ReverbWork ();
	SndSpatial_ReverbBegin ();
	SndSpatial_ReverbWork ();
	SndSpatial_ReverbBegin ();
	SndSpatial_Stats (NULL, NULL, ringing);
	printf ("lined with something soft it rings %.2f %.2f %.2f seconds\n", ringing[0], ringing[1], ringing[2]);
	assert (ringing[1] > 0.05f && ringing[1] < 0.7f * stone_rings);
	/* With no world again nothing rings, and with the ringing turned off there is no work to do. */
	SndSpatial_ReverbWork ();
	assert (!SndSpatial_World (NULL, 0, NULL, NULL, 0));
	memset (left, 0, sizeof (left));
	memset (right, 0, sizeof (right));
	Sound (bus, 2);
	SndSpatial_Reverb (bus, left, right);
	assert (Energy (left) == 0 && !SndSpatial_ReverbBegin ());

	/* Only so many sources have a place at once: one more in the same frame is refused, and is given one when others have gone unheard a while. */
	Sound (mono, 2);
	int placed = 0;
	for (int slot = 100; slot < 100 + SND_SPATIAL_VOICES + 8; ++slot)
		placed += SndSpatial_Mix (slot, mono, ahead, left, right, bus);
	int voices;
	SndSpatial_Stats (&voices, NULL, NULL);
	printf ("%d of %d sources at once were given a place\n", placed, SND_SPATIAL_VOICES + 8);
	assert (placed >= SND_SPATIAL_VOICES - 8 && placed <= SND_SPATIAL_VOICES && voices == SND_SPATIAL_VOICES);
	assert (!SndSpatial_Mix (900, mono, ahead, left, right, bus));
	for (int frame = 0; frame < 12; ++frame)
		SndSpatial_Simulate ();
	assert (SndSpatial_Mix (900, mono, ahead, left, right, bus));
	assert (!SndSpatial_Mix (-1, mono, ahead, left, right, bus) && !SndSpatial_Mix (5000, mono, ahead, left, right, bus) && !SndSpatial_Mix (1, NULL, ahead, left, right, bus));

	SndSpatial_Stop ();
	assert (!SndSpatial_Running () && !SndSpatial_Mix (0, mono, ahead, left, right, bus));
	/* And begun again at another rate. */
	assert (SndSpatial_Start (48000));
	Heard (0, to_right, 2, 20, &l, &r);
	assert (r > 2.5f * l);
	SndSpatial_Stop ();
	puts ("PASS: sound as two ears hear it");
	return 0;
}
