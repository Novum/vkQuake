/* A sky of clouds: a volume of a size that comes round at its sides, with
 * warm damp air let into the bottom of it here and there. No engine
 * dependencies. */
#ifndef QUIVER_VOLUME_CLOUDS_H
#define QUIVER_VOLUME_CLOUDS_H
#include "volume_sim.h"

#define CLOUDS_ACROSS 128 /* cells along each side */
#define CLOUDS_HIGH	  32  /* and from the underside to the top */

typedef struct clouds_s clouds_t;

/* A sky with about `cover` of it under cloud, 0 to 1, there from the start. */
clouds_t *Clouds_Create (float cover);
void	  Clouds_Free (clouds_t *clouds);
/* How much of it is to be under cloud from here on: it comes to that slowly. */
void Clouds_Cover (clouds_t *clouds, float cover);
/* Takes it `seconds` on: air is let in where the weather has it rise, and
 * the volume is stepped. */
void Clouds_Step (clouds_t *clouds, float seconds);
/* The volume it is, a cell a unit across. */
volume_t *Clouds_Volume (clouds_t *clouds);
/* How much of the sky has cloud over it, looked at straight up: 0 to 1. */
float Clouds_Covered (const clouds_t *clouds);
#endif
