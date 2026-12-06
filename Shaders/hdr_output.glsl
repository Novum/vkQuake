// HDR10: what a screen that can show more light than white is sent. Light in
// nits, in the colours of Rec. 2020, each through the curve of SMPTE ST 2084.
// Quake/hdr_output.c has the same in C, and the way back.
#ifndef QUIVER_HDR_OUTPUT_GLSL
#define QUIVER_HDR_OUTPUT_GLSL

// The curve: light from nothing to 10000 nits, laid on 0 to 1.
vec3 hdr10_curve (vec3 nits)
{
	const float m1 = 2610.0 / 16384.0, m2 = 2523.0 / 4096.0 * 128.0;
	const float c1 = 3424.0 / 4096.0, c2 = 2413.0 / 4096.0 * 32.0, c3 = 2392.0 / 4096.0 * 32.0;
	const vec3	part = pow (clamp (nits, vec3 (0.0), vec3 (10000.0)) / 10000.0, vec3 (m1));
	return pow ((c1 + c2 * part) / (1.0 + c3 * part), vec3 (m2));
}

// Light in the colours an ordinary screen has, as the same light in the colours of Rec. 2020 (ITU-R BT.2087).
vec3 hdr10_wide (vec3 narrow)
{
	return mat3 (0.6274, 0.0691, 0.0164, 0.3293, 0.9195, 0.0880, 0.0433, 0.0114, 0.8956) * narrow;
}

// What the screen is sent for a point of the picture as an ordinary screen is sent it, where that may go above
// 1: white is `white` nits, and nothing is brighter than `most` nits.
vec3 hdr10_signal (vec3 shown, float white, float most)
{
	const vec3 nits = min (pow (max (shown, vec3 (0.0)), vec3 (2.2)) * white, vec3 (most));
	return hdr10_curve (hdr10_wide (nits));
}
#endif
