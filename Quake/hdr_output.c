/* HDR10: what a screen that can show more light than white is sent. */
#include "hdr_output.h"
#include <math.h>

/* SMPTE ST 2084. */
static const float pq_m1 = 2610.0f / 16384.0f, pq_m2 = 2523.0f / 4096.0f * 128.0f;
static const float pq_c1 = 3424.0f / 4096.0f, pq_c2 = 2413.0f / 4096.0f * 32.0f, pq_c3 = 2392.0f / 4096.0f * 32.0f;

float HdrOutput_Signal (float nits)
{
	if (!(nits > 0)) return 0;
	const float part = powf (fminf (nits, 10000.0f) / 10000.0f, pq_m1);
	return powf ((pq_c1 + pq_c2 * part) / (1.0f + pq_c3 * part), pq_m2);
}

float HdrOutput_Nits (float signal)
{
	if (!(signal > 0)) return 0;
	const float part = powf (fminf (signal, 1.0f), 1.0f / pq_m2);
	const float over = part - pq_c1;
	return over > 0 ? 10000.0f * powf (over / (pq_c2 - pq_c3 * part), 1.0f / pq_m1) : 0;
}

/* ITU-R BT.2087: between the colours of Rec. 709 and of Rec. 2020, as light. */
void HdrOutput_Wide (const float narrow[3], float wide[3])
{
	const float r = narrow[0], g = narrow[1], b = narrow[2];
	wide[0] = 0.6274f * r + 0.3293f * g + 0.0433f * b;
	wide[1] = 0.0691f * r + 0.9195f * g + 0.0114f * b;
	wide[2] = 0.0164f * r + 0.0880f * g + 0.8956f * b;
}

void HdrOutput_Narrow (const float wide[3], float narrow[3])
{
	const float r = wide[0], g = wide[1], b = wide[2];
	narrow[0] = 1.6605f * r - 0.5876f * g - 0.0728f * b;
	narrow[1] = -0.1246f * r + 1.1329f * g - 0.0083f * b;
	narrow[2] = -0.0182f * r - 0.1006f * g + 1.1187f * b;
}

float HdrOutput_Headroom (bool on, float white_nits, float most_nits)
{
	if (!on || !(white_nits > 0)) return 0;
	const float white = fminf (fmaxf (white_nits, 40.0f), 1000.0f), most = fminf (fmaxf (most_nits, white), 10000.0f);
	return most / white;
}

void HdrOutput_ToOrdinary (void *points, int count, bool red_low, float white_nits)
{
	uint8_t		*bytes = (uint8_t *)points;
	const float white = white_nits > 0 ? white_nits : 203.0f;
	for (int i = 0; i < count; ++i, bytes += 4)
	{
		const uint32_t word = (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
		const uint32_t low = word & 1023u, middle = (word >> 10) & 1023u, high = (word >> 20) & 1023u;
		const float wide[3] = {
			HdrOutput_Nits ((float)(red_low ? low : high) / 1023.0f) / white, HdrOutput_Nits ((float)middle / 1023.0f) / white,
			HdrOutput_Nits ((float)(red_low ? high : low) / 1023.0f) / white};
		float light[3];
		HdrOutput_Narrow (wide, light);
		/* What is brighter than white comes out as bright as white, all three colours less by as much: it keeps its colour. */
		const float most = fmaxf (light[0], fmaxf (light[1], light[2]));
		if (most > 1.0f)
			for (int c = 0; c < 3; ++c)
				light[c] /= most;
		for (int c = 0; c < 3; ++c)
		{
			const float shown = light[c] > 0 ? powf (fminf (light[c], 1.0f), 1.0f / 2.2f) : 0;
			bytes[c] = (uint8_t)(shown * 255.0f + 0.5f);
		}
		bytes[3] = 255;
	}
}
