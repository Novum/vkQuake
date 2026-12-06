/* How a player holds itself: how fast it may go for the wind it has left,
 * and how far it leans. Pure maths with no engine dependencies; sv_stance.c
 * feeds it the server's state. See docs/stance.md. */
#ifndef QUIVER_STANCE_H
#define QUIVER_STANCE_H
#include <stdbool.h>

typedef struct
{
	float walk;		/* units a second, not running */
	float run;		/* running, fresh */
	float tired;	/* running, spent: still faster than walking */
	float lasts;	/* seconds of running a full wind is good for; 0 for ever */
	float recovers; /* seconds of walking that get it all back */
	float crouch;	/* the share of walking speed a crouched player has */
} stance_speeds_t;

/* Wind is 1 fresh and 0 spent. Running spends it; walking gets it back, and
 * standing still gets it back half as fast again. */
float Stance_Wind (float wind, bool running, bool moving, float seconds, const stance_speeds_t *speeds);
/* The fastest a player may go. Running, it is as fast as it can run until
 * its wind is more than two fifths gone, and slows from there to its tired
 * pace: it is never out of wind altogether. Crouched, it does not run. */
float Stance_Speed (float wind, bool running, bool crouched, const stance_speeds_t *speeds);

/* Leaning is two numbers from -1 to 1: to the right, and up. Moves `lean`
 * toward `want` at a pace that takes `whole` seconds from upright to full. */
void Stance_Lean (float lean[2], const float want[2], float seconds, float whole);
/* The mouse, while leaning. `moved` is how far it would have turned the
 * view in `seconds`, in degrees to the right and down. A slow movement
 * leans and a quick one aims: under `slow` degrees a second it is all lean,
 * over `fast` all aim, and between them it is shared. A slow movement
 * never aims: what leaning cannot take, being as far over as it goes, is
 * lost.
 *
 * `want` is the lean asked for, to the right and up, -1 to 1, and `whole`
 * the degrees of mouse a full lean takes. `pace` is the mouse's speed as it
 * has lately been, kept between calls so that one odd frame decides
 * nothing. `aim` is given the degrees to turn the view by, right and down. */
void Stance_LeanMouse (float want[2], float *pace, const float moved[2], float seconds, float whole, float slow, float fast, float aim[2]);
/* Turning that is owed to the view is paid out a part at a time, so that it
 * comes eased and not in jolts: each call pays the share of what is owed
 * that `seconds` is of `ease`, as a thing settling does, and what is left
 * is still owed. All of it is paid in the end. With no ease it is all paid
 * at once. `owed` and `pay` are degrees, to the right and down. */
void Stance_EaseAim (float owed[2], float seconds, float ease, float pay[2]);
/* Where a lean puts the eye from where it was: `side` units to the right at
 * full lean, `up` units up, `down` units down. `right` is the unit
 * direction to the player's right, level with the ground. */
void Stance_LeanOffset (const float lean[2], const float right[3], float side, float up, float down, float offset[3]);
#endif
