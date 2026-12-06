/* HDR10: what a screen that can show more light than white is sent. No engine
 * or Vulkan dependencies.
 *
 * A picture for such a screen has its light in nits, in the colours of
 * Rec. 2020, each put through the curve of SMPTE ST 2084, which lays light
 * from nothing to 10000 nits on 0 to 1 as the eye tells its steps apart. */
#ifndef QUIVER_HDR_OUTPUT_H
#define QUIVER_HDR_OUTPUT_H
#include <stdbool.h>
#include <stdint.h>

/* The curve, and back. */
float HdrOutput_Signal (float nits);
float HdrOutput_Nits (float signal);
/* Light in the colours an ordinary screen has, as the same light in the colours of Rec. 2020; and back. */
void HdrOutput_Wide (const float narrow[3], float wide[3]);
void HdrOutput_Narrow (const float wide[3], float narrow[3]);
/* How many times as bright as white the brightest of a picture may be, for white of so many nits on a screen that
 * gives so many at most. 0 when the screen is to be sent an ordinary picture. */
float HdrOutput_Headroom (bool on, float white_nits, float most_nits);

/* A picture as such a screen was sent it, each point 32 bits with 10 to a colour, made a picture for an ordinary
 * screen in place: four bytes a point, red first. `red_low` is so of VK_FORMAT_A2B10G10R10_UNORM_PACK32, which has
 * red in its low bits, and not of A2R10G10B10. What is as bright as `white_nits` comes out white; what is brighter
 * comes out as bright as white, in its own colour. */
void HdrOutput_ToOrdinary (void *points, int count, bool red_low, float white_nits);
#endif
