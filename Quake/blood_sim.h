/* Blood as drops: a little of what a liquid does. No engine dependencies.
 *
 * A drop is a ball of some size. In the air it falls. Two that touch become
 * one, as large as both; nothing draws them together. A drop that meets the
 * world stays on it. On a floor a large drop spreads into a pool, and of
 * the small ones two in three do: the rest stay round where they landed, a
 * bead. On a wall a drop runs down, the faster the larger it is, and under
 * a ceiling it hangs for a moment and falls. Drops dry up in the end, the
 * newest last.
 *
 * It is no fluid solver: nothing flows, and a pool is one flat drop. What it
 * gives is blood that gathers, runs and lies where it fell.
 */
#ifndef QUIVER_BLOOD_SIM_H
#define QUIVER_BLOOD_SIM_H
#include <stdbool.h>
#include <stdint.h>

enum
{
	BLOOD_GONE,	   /* no drop: the place is free */
	BLOOD_FALLING, /* in the air */
	BLOOD_POOLED,  /* lying on a floor */
	BLOOD_RUNNING, /* on a wall */
	BLOOD_HANGING  /* under a ceiling */
};

typedef struct
{
	float	 position[3], velocity[3];
	float	 radius; /* of the ball it would be in the air */
	float	 normal[3]; /* of what it is on, facing out of it */
	float	 age;	 /* seconds since it was made, or since it last took in another */
	float	 held;	 /* seconds it has been where it is: on a floor, under a ceiling */
	uint8_t	 state;
	uint8_t	 awake; /* it has lately moved, landed or grown: a pool that has not is not looked at again until something comes to it */
	uint8_t	 bead;	/* lying on a floor it has not spread: it is round still */
	float	 creeps; /* a pool that goes on spreading after it has landed: how many times as wide it ends, or 0 for one that does not */
	uint32_t born; /* counts up with every new drop in a place: what draws it knows a new one by this */
} blood_drop_t;

typedef struct
{
	blood_drop_t *drops; /* the caller's: a drop stays in its place for as long as it lasts */
	uint32_t	  capacity;
	uint32_t	  live;
} blood_t;

typedef struct
{
	float gravity;	/* units a second squared */
	float lifetime; /* seconds a drop lasts; 0 for ever */
	float fade;		/* and the last of those in which it dries up */
	float largest;	/* the largest a drop may grow, as a radius */
	float merge;	/* two drops nearer than this share of their sizes added are one */
	float run;		/* how fast a drop of radius 1 runs down a wall, in units a second */
	float hang;		/* seconds a drop of radius 1 hangs under a ceiling */
	float spread;	/* how many times its radius a pool of radius 1 is across, when it has landed and spread */
	/* A pool is thin, and a large one hardly thicker than a small one: its
	 * width goes up faster than its radius, by this power of it, and what
	 * is in it is spread as thin as that leaves. 1 is a pool of one shape
	 * whatever its size. */
	float flatten;
	/* Some pools go on spreading, slowly, after they have landed: this
	 * share of them, to as much as `creep_far` times as wide, over
	 * `creep_time` seconds, thinner as they go. */
	float creep, creep_far, creep_time;
	float small;	/* a drop under this radius is small */
	float pools;	/* the share of small drops that spread into a pool on a floor, 0 to 1: the rest stay beads */
} blood_settings_t;

void Blood_DefaultSettings (blood_settings_t *settings);

/* What stops a drop: the way from `from` to `to`. True if something is in
 * the way, with how far along (0 to 1) and its unit normal there. */
typedef bool (*blood_trace_fn) (void *user, const float from[3], const float to[3], float *fraction, float normal[3]);

void Blood_Init (blood_t *blood, blood_drop_t *drops, uint32_t capacity);
/* A new drop in the air. With no place free it takes the oldest drop's.
 * Returns the place it is in, or -1 for one that cannot be made. */
int Blood_Spawn (blood_t *blood, const float position[3], const float velocity[3], float radius);
void Blood_Step (blood_t *blood, const blood_settings_t *settings, float seconds, blood_trace_fn trace, void *user);
/* How a drop is drawn: a ball of radius 1 stretched by this much along x,
 * y and z, about `middle`. A drop falling is a ball, a little long in the
 * way it falls; a pool is wide and flat; a bead is a ball sat a little
 * into the floor; a drop on a wall is long downward; one that is drying up
 * is smaller. False for no drop. */
bool Blood_Shape (const blood_drop_t *drop, const blood_settings_t *settings, float middle[3], float stretch[3]);
#endif
