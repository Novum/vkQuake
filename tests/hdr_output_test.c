/* What an HDR10 screen is sent: the curve of ST 2084 against the numbers the standards give for it, the colours of
 * Rec. 2020, how much brighter than white a screen may show, and a picture made for an ordinary screen again. */
#include "hdr_output.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t packed (float r, float g, float b, bool red_low)
{
	const uint32_t rr = (uint32_t)(r * 1023.0f + 0.5f), gg = (uint32_t)(g * 1023.0f + 0.5f), bb = (uint32_t)(b * 1023.0f + 0.5f);
	return (red_low ? rr | gg << 10 | bb << 20 : bb | gg << 10 | rr << 20) | 3u << 30;
}

int main (void)
{
	/* The curve: nothing is 0 and 10000 nits is 1. 100 nits is 0.508 and 1000 is 0.752, as ST 2084 has them, and the
	 * white of BT.2408, 203 nits, is 58 parts in a hundred. */
	assert (HdrOutput_Signal (0) == 0 && HdrOutput_Signal (-5) == 0 && fabsf (HdrOutput_Signal (10000) - 1) < 1e-5f);
	assert (fabsf (HdrOutput_Signal (100) - 0.5081f) < 0.0005f && fabsf (HdrOutput_Signal (1000) - 0.7518f) < 0.0005f);
	assert (fabsf (HdrOutput_Signal (203) - 0.5807f) < 0.0005f);
	assert (HdrOutput_Signal (20000) == HdrOutput_Signal (10000) && isfinite (HdrOutput_Signal (NAN)));
	/* It rises all the way, and comes back to the light it was given. */
	float last = 0;
	for (float nits = 0.01f; nits < 10000; nits *= 1.3f)
	{
		const float signal = HdrOutput_Signal (nits);
		assert (signal > last && signal < 1);
		assert (fabsf (HdrOutput_Nits (signal) - nits) < 0.002f * nits + 1e-4f);
		last = signal;
	}
	assert (HdrOutput_Nits (0) == 0 && fabsf (HdrOutput_Nits (1) - 10000) < 1 && HdrOutput_Nits (2) == HdrOutput_Nits (1));

	/* The colours: white is white in both, an ordinary screen's red is well inside the wider one's, and there and back
	 * is where it began. */
	float wide[3], narrow[3];
	HdrOutput_Wide ((const float[3]){1, 1, 1}, wide);
	assert (fabsf (wide[0] - 1) < 1e-3f && fabsf (wide[1] - 1) < 1e-3f && fabsf (wide[2] - 1) < 1e-3f);
	HdrOutput_Wide ((const float[3]){1, 0, 0}, wide);
	assert (fabsf (wide[0] - 0.6274f) < 1e-4f && fabsf (wide[1] - 0.0691f) < 1e-4f && fabsf (wide[2] - 0.0164f) < 1e-4f);
	const float colours[4][3] = {{1, 0, 0}, {0.2f, 0.9f, 0.1f}, {0, 0, 3}, {0.5f, 0.5f, 0.5f}};
	for (int i = 0; i < 4; ++i)
	{
		HdrOutput_Wide (colours[i], wide);
		assert (wide[0] >= 0 && wide[1] >= 0 && wide[2] >= 0);
		HdrOutput_Narrow (wide, narrow);
		for (int c = 0; c < 3; ++c)
			assert (fabsf (narrow[c] - colours[i][c]) < 2e-3f * (1 + colours[i][c]));
	}

	/* How many times as bright as white: none when the screen is sent an ordinary picture, the most over white
	 * otherwise, never less than 1, and of numbers a screen has. */
	assert (HdrOutput_Headroom (false, 203, 1000) == 0 && HdrOutput_Headroom (true, 0, 1000) == 0);
	assert (fabsf (HdrOutput_Headroom (true, 203, 1000) - 1000.0f / 203.0f) < 1e-4f);
	assert (HdrOutput_Headroom (true, 300, 100) == 1 && HdrOutput_Headroom (true, 1, 400) == 10 && HdrOutput_Headroom (true, 100, 1e9f) == 100);

	/* A picture made for an ordinary screen again. White at 203 nits comes out white whichever end red is at; a red
	 * comes out red at the end it was put in; half of white, as light, comes out as a screen is sent half of white;
	 * and what is five times as bright as white comes out as bright as white, in its own colour. */
	const float white = HdrOutput_Signal (203);
	for (int red_low = 0; red_low < 2; ++red_low)
	{
		uint32_t points[4];
		float	 red[3], half[3], bright[3];
		HdrOutput_Wide ((const float[3]){203 * 0.5f, 0, 0}, red);
		HdrOutput_Wide ((const float[3]){203 * 0.5f, 203 * 0.5f, 203 * 0.5f}, half);
		HdrOutput_Wide ((const float[3]){203 * 5.0f, 203 * 2.5f, 0}, bright);
		points[0] = packed (white, white, white, red_low);
		points[1] = packed (HdrOutput_Signal (red[0]), HdrOutput_Signal (red[1]), HdrOutput_Signal (red[2]), red_low);
		points[2] = packed (HdrOutput_Signal (half[0]), HdrOutput_Signal (half[1]), HdrOutput_Signal (half[2]), red_low);
		points[3] = packed (HdrOutput_Signal (bright[0]), HdrOutput_Signal (bright[1]), HdrOutput_Signal (bright[2]), red_low);
		uint8_t bytes[16];
		memcpy (bytes, points, sizeof (bytes));
		HdrOutput_ToOrdinary (bytes, 4, red_low, 203);
		assert (bytes[0] >= 253 && bytes[1] >= 253 && bytes[2] >= 253 && bytes[3] == 255);
		const int half_sent = (int)(powf (0.5f, 1 / 2.2f) * 255 + 0.5f);
		assert (abs (bytes[4] - half_sent) <= 3 && bytes[5] <= 12 && bytes[6] <= 12);
		assert (abs (bytes[8] - half_sent) <= 3 && abs (bytes[9] - half_sent) <= 3 && abs (bytes[10] - half_sent) <= 3);
		/* As bright as white and no brighter, and green still half of red, as light. */
		assert (bytes[12] >= 252 && abs (bytes[13] - (int)(powf (0.5f, 1 / 2.2f) * 255 + 0.5f)) <= 4 && bytes[14] <= 12);
	}
	puts ("PASS: the curve of ST 2084, the colours of Rec. 2020, headroom, and a picture for an ordinary screen again");
	return 0;
}
