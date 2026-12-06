/* Bodies that may not stand in each other, each with somewhere to go this
 * tick. No engine dependencies.
 *
 * A body stops short of whoever is in its way. Behind someone on the move it
 * waits its turn; round someone who has stopped it goes, with what is left
 * of its step. Where two overlap all the same, each is pushed away from the
 * other. That is the whole of it: nobody looks further ahead than one step.
 * It makes a crowd close up behind those who have stopped, instead of
 * pressing into one spot. Where bodies end up is for the caller to check
 * against its floors.
 */
#ifndef QUIVER_NAV_CROWD_H
#define QUIVER_NAV_CROWD_H
#include <stdbool.h>
#include <stdint.h>

/* The body stood still last tick: it had arrived, or was held. Others go
 * round it, where they wait behind a body that is on the move. */
#define NAV_BODY_SETTLED 1u

/* The body is left as it is this tick: in the others' way, but neither
 * pushed nor moved, and it costs next to nothing. For the caller to give to
 * those that have nowhere to go, on the ticks it does not ask them. */
#define NAV_BODY_ASLEEP 2u

typedef struct
{
	float	 position[3]; /* where it stands; z: the height of its floor */
	float	 radius;	  /* 0: in nobody's way, and nobody in its */
	float	 step[2];	  /* where it means to go this tick, from position */
	uint32_t flags;
} nav_body_t;

/* The move is not the step asked for. */
#define NAV_MOVE_CHANGED 1u
/* Someone ahead left the body less than a quarter of its step, and it did
 * not take it. */
#define NAV_MOVE_HELD 2u

typedef struct
{
	float	 move[2]; /* from position */
	uint32_t flags;
} nav_move_t;

/* Scratch memory, reused from one call to the next. One serves one thread. */
typedef struct nav_crowd_s nav_crowd_t;
nav_crowd_t *NavCrowd_Create (void);
void NavCrowd_Destroy (nav_crowd_t *crowd);

/* For each body, the move to make this tick in place of its step.
 *
 * Bodies are taken one at a time, in the order they are listed, each among
 * the others as they are by then: those listed before it where their moves
 * put them, the rest where they stand. A body is first moved out of those it
 * stands in, by half of each overlap and no more than its own radius in all.
 * Then its step is cut short where it would run into a body ahead; if that
 * body is settled, what is left of the step is turned along its side, and
 * cut short again. A body left with less than a quarter of its step does not
 * take it at all, and is held. Bodies more than `level` apart in height do
 * not meet.
 *
 * So no step puts a body into another, and of two that want the same gap the
 * one listed first has it. A body looks at the first 32 bodies it finds
 * within its step's length of where it stands, and no further than four
 * times the width of the bodies of its own size. Bodies of very different
 * sizes cost little more than bodies of one: small ones are looked for in
 * small cells.
 *
 * False when memory ran out; the moves are then the steps. */
bool NavCrowd_Resolve (nav_crowd_t *crowd, const nav_body_t *bodies, uint32_t count, float level, nav_move_t *moves);
/* The deepest overlap the last call found a body in when its turn came. */
float NavCrowd_Deepest (const nav_crowd_t *crowd);
#endif
