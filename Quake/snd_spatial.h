/* Sound as two ears hear it, by Valve's Steam Audio. No engine dependencies.
 *
 * Without it a sound is louder in one ear than the other and that is all.
 * With it a sound has a place: each ear hears it as a head would have it
 * (a head-related transfer function), what stands between it and the
 * listener is in its way and lets through only so much of it, the low notes
 * more than the high, and the room the listener stands in rings with what
 * is heard in it, for as long as that room would.
 *
 * Built only where Steam Audio's SDK is found (USE_STEAM_AUDIO): without it
 * nothing here starts, and the caller mixes as it always did.
 *
 * Sound is handled a frame at a time, SND_SPATIAL_FRAME samples of one
 * channel as floats. A source is a slot the caller numbers, one for each of
 * its own channels. Only so many sources at once are given a place; the
 * rest are refused and are the caller's to mix.
 *
 * All of it is called from one thread, but for SndSpatial_ReverbWork, which
 * is the long work of finding how the room rings and may be run on another:
 * between SndSpatial_ReverbBegin saying there is work and that work being
 * done, the world must not be changed. */
#ifndef QUIVER_SND_SPATIAL_H
#define QUIVER_SND_SPATIAL_H
#include <stdbool.h>

#define SND_SPATIAL_FRAME  256
#define SND_SPATIAL_VOICES 64

typedef struct
{
	float occlusion; /* how much of what is in a sound's way counts, 0 to 1: at 0 a wall is not in the way at all */
	float reverb;	 /* how loud the room's ringing is beside the sound itself: 0 for none */
	float unit;		 /* metres to one of the caller's units of length */
} snd_spatial_settings_t;

/* Whether this build has Steam Audio in it at all. */
bool SndSpatial_Available (void);
/* Begins, for sound at so many samples a second. False if it cannot. */
bool SndSpatial_Start (int rate);
void SndSpatial_Stop (void);
bool SndSpatial_Running (void);
void SndSpatial_Settings (const snd_spatial_settings_t *settings);

/* The world that is in a sound's way and that a room's ringing comes off:
 * corners, and faces of three corners each, anticlockwise seen from in
 * front, each of a material, in the caller's units and axes (x forward, y
 * left, z up). None, or no faces, for no world: nothing is in the way then
 * and nothing rings. Not to be called while there is reverb work begun and
 * not yet done. */
typedef enum
{
	SND_SPATIAL_GENERIC,
	SND_SPATIAL_BRICK,
	SND_SPATIAL_CONCRETE,
	SND_SPATIAL_CERAMIC,
	SND_SPATIAL_GRAVEL,
	SND_SPATIAL_CARPET,
	SND_SPATIAL_GLASS,
	SND_SPATIAL_PLASTER,
	SND_SPATIAL_WOOD,
	SND_SPATIAL_METAL,
	SND_SPATIAL_ROCK,
	SND_SPATIAL_CLOTH, /* a hanging: it keeps much of what falls on it and lets a good part through */
	SND_SPATIAL_MATERIALS
} snd_spatial_material_t;
/* The material of a name, "brick", "cloth": whatever case it is in. Less than 0 for a name that is none of them. This
 * one answers in an engine built without Steam Audio too. */
int SndSpatial_MaterialNamed (const char *name);
bool SndSpatial_World (const float (*corners)[3], int corner_count, const int (*faces)[3], const unsigned char *materials, int face_count);

/* What moves in the world, a door, a lift: a shape, given once about its own origin as the world is given, and movers of
 * that shape, each put where it is and turned as it is as often as that changes. A mover is known by a number of the
 * caller's own. The movers are placed in rounds: each that is there is placed, and SndSpatial_MoversPlaced then takes
 * away those that were not and has the rest stand where they were put. Shapes and movers go when the world is given
 * again. Like the world, none of this is done while there is reverb work begun and not yet done: a round begun then is
 * no round, and SndSpatial_MoversPlaced says so with less than 0. */
#define SND_SPATIAL_SHAPES 512
#define SND_SPATIAL_MOVERS 512
bool SndSpatial_Shape (int shape, const float (*corners)[3], int corner_count, const int (*faces)[3], const unsigned char *materials, int face_count);
bool SndSpatial_MoverPlace (int key, int shape, const float origin[3], const float forward[3], const float left[3], const float up[3]);
int	 SndSpatial_MoversPlaced (void);

/* Where the listener is and how it is turned. */
void SndSpatial_Listener (const float origin[3], const float forward[3], const float right[3], const float up[3]);
/* A slot has begun another sound: nothing of the last is left in it. */
void SndSpatial_SourceBegan (int slot);
/* Finds what is in the way of every source that has been mixed since this was last called. Some thirty times a second is plenty. */
void SndSpatial_Simulate (void);
/* A frame of one source, as heard from where it is: added to the two ears, and to the bus the room's ringing is made of. False
 * if the source has no place given it, and nothing was added. */
bool SndSpatial_Mix (int slot, const float *mono, const float origin[3], float *left, float *right, float *bus);
/* The room's ringing for a frame of all that was heard in it, added to the two ears. */
void SndSpatial_Reverb (const float *bus, float *left, float *right);

/* True if there is work to be done on how the room rings: the caller then has SndSpatial_ReverbWork run, on any thread, once. */
bool SndSpatial_ReverbBegin (void);
void SndSpatial_ReverbWork (void);
/* Whether work that was begun is not yet done. */
bool SndSpatial_ReverbWorking (void);

/* For the curious: how many sources have a place, how much of the last one simulated was in the clear, and how long the room rings, in seconds, low notes to high. */
void SndSpatial_Stats (int *voices, float *clear, float ringing[3]);
#endif
