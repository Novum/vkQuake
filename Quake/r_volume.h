/* What hangs in the air, on the graphics card: a volume's cells in a
 * texture that the world is laid over again and again, and its drawing. */
#ifndef QUIVER_R_VOLUME_H
#define QUIVER_R_VOLUME_H
#include "volume_sim.h"

typedef struct r_volume_s r_volume_t;

/* How a volume looks. */
typedef struct
{
	float stuff[3];	 /* what colour it is in white light */
	float stops;	 /* how much of the light a unit of it as thick as 1 stops */
	float glow[3];	 /* the colour of its fire */
	float glows_at;	 /* how warm it is before it is fire */
	float fire_stops; /* how much of the light a unit of fire stops, where it is 1 warmer than that */
	float fire_bright; /* how bright fire is: 1 as made */
	float curl;		 /* how many units its curls are across */
	float eaten;	 /* how much of it they eat: 0 for none */
	float drift;	 /* how fast they go up, in units a second */
	float finer;	 /* how many times finer the small curls are */
	float least;	 /* the least light there is on it */
	float shade;	 /* how much it shades itself */
	float onward;	 /* how much more light it throws the way the light was going than back: 0 for the same all round */
	float stride;	 /* how many cells between two looks along a line of sight */
	float grain;	 /* how much each point of the screen is made lighter or darker than the next, at most: 0 for none */
} r_volume_look_t;

/* The light of the map at a place, as a share of full for each colour. */
typedef void (*r_volume_light_t) (const float at[3], float light[3]);

/* A texture of so many cells a side, each a multiple of eight, for a volume
 * with cells of `cell` units. A `whole` volume is one of that size that
 * comes round on itself: each of its blocks has its place. Any other is
 * shown where it is within half the texture of the eye. */
r_volume_t *R_Volume_Create (const int cells[3], float cell, qboolean whole);
/* Nothing of it is shown any more. */
void R_Volume_Clear (r_volume_t *shown);
/* What a volume now has is what is shown from here on, come to over
 * `seconds` from what was shown before. `light`, if not NULL, is asked for
 * the light at the corners of the blocks there is something in. */
void R_Volume_Show (r_volume_t *shown, const volume_t *volume, const float eye[3], float seconds, r_volume_light_t light);
/* What a shader of its own needs to go through it: its cells, the curls,
 * and how far along it is from what was shown before to what is shown now,
 * 0 to 1. False if there is nothing of it to draw. */
qboolean R_Volume_Textures (const r_volume_t *shown, VkDescriptorSet *cells, VkDescriptorSet *curls, float *along);
/* How many blocks of it are shown. */
uint32_t R_Volume_Shown (const r_volume_t *shown);
/* Draws it over what has been drawn, where the soft particles are drawn. */
void R_Volume_Draw (cb_context_t *cbx, r_volume_t *shown, const r_volume_look_t *look);
#endif
