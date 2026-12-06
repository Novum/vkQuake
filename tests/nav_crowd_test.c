/* Bodies that keep out of each other: pushed apart where they overlap,
 * stopping short of and going round those ahead, a crowd that gathers round
 * a spot without pressing into it, and the cost for 8192, printed and not
 * asserted. */
#include "nav_crowd.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double Now (void)
{
	struct timespec t;
	clock_gettime (CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1e3 + (double)t.tv_nsec * 1e-6;
}

static uint32_t random_state = 7;
static float Random (float low, float high)
{
	random_state = random_state * 1664525u + 1013904223u;
	return low + (high - low) * (float)(random_state >> 8) / 16777216.0f;
}

/* The deepest overlap among the bodies, and how many pairs overlap. */
static float Overlap (const nav_body_t *b, uint32_t count, uint32_t *pairs)
{
	float deepest = 0;
	*pairs = 0;
	for (uint32_t i = 0; i < count; ++i)
		for (uint32_t j = i + 1; j < count; ++j)
		{
			const float overlap = b[i].radius + b[j].radius - hypotf (b[i].position[0] - b[j].position[0], b[i].position[1] - b[j].position[1]);
			if (overlap > 0.02f && fabsf (b[i].position[2] - b[j].position[2]) <= 32)
			{
				++*pairs;
				if (overlap > deepest) deepest = overlap;
			}
		}
	return deepest;
}

static float Apart (const nav_body_t *a, const nav_body_t *b)
{
	return hypotf (a->position[0] - b->position[0], a->position[1] - b->position[1]);
}

/* One tick: every body makes the move it is given. */
static void Tick (nav_crowd_t *crowd, nav_body_t *bodies, uint32_t count, nav_move_t *moves)
{
	assert (NavCrowd_Resolve (crowd, bodies, count, 32, moves));
	for (uint32_t i = 0; i < count; ++i)
	{
		bodies[i].position[0] += moves[i].move[0];
		bodies[i].position[1] += moves[i].move[1];
	}
}

#define BODY(x, y, z, r)			  {{x, y, z}, r, {0, 0}, 0}
#define STANDER(x, y, r)			  {{x, y, 0}, r, {0, 0}, NAV_BODY_SETTLED}
#define WALKER(x, y, r, step_x, step_y) {{x, y, 0}, r, {step_x, step_y}, 0}

/* Bodies walking to the middle, where those within `reach` of it stop. A
 * body is settled when it stopped there or was held on the tick before.
 * Returns how many are settled after the last tick. */
static uint32_t Gather (nav_crowd_t *crowd, nav_body_t *bodies, nav_move_t *moves, uint32_t count, float reach, const float *speed, int ticks, float *deepest_ever)
{
	uint32_t settled = 0;
	*deepest_ever = 0;
	for (int tick = 0; tick < ticks; ++tick)
	{
		settled = 0;
		for (uint32_t i = 0; i < count; ++i)
		{
			const float distance = hypotf (bodies[i].position[0], bodies[i].position[1]);
			const bool	held = tick && (moves[i].flags & NAV_MOVE_HELD), arrived = distance <= reach;
			bodies[i].flags = held || arrived ? NAV_BODY_SETTLED : 0;
			settled += held || arrived;
			const float pace = arrived ? 0 : (speed[i] < distance - reach ? speed[i] : distance - reach) / distance;
			bodies[i].step[0] = -bodies[i].position[0] * pace;
			bodies[i].step[1] = -bodies[i].position[1] * pace;
		}
		Tick (crowd, bodies, count, moves);
		if (NavCrowd_Deepest (crowd) > *deepest_ever && tick > 20) *deepest_ever = NavCrowd_Deepest (crowd);
	}
	return settled;
}

int main (void)
{
	nav_crowd_t *crowd = NavCrowd_Create ();
	assert (crowd);
	nav_move_t moves[8];
	/* Nothing to do is done; without scratch memory a body keeps its step. */
	assert (NavCrowd_Resolve (crowd, NULL, 0, 32, moves) && !NavCrowd_Resolve (NULL, NULL, 0, 32, moves) && NavCrowd_Deepest (NULL) == 0);
	{
		nav_body_t alone[1] = {WALKER (0, 0, 8, 3, -2)};
		memset (moves, 0x7f, sizeof (moves));
		assert (!NavCrowd_Resolve (NULL, alone, 1, 32, moves) && moves[0].move[0] == 3 && moves[0].move[1] == -2 && moves[0].flags == 0);
		assert (!NavCrowd_Resolve (crowd, alone, 1, 32, NULL));
		/* With nobody about, the step is the move, to the bit. */
		memset (moves, 0x7f, sizeof (moves));
		assert (NavCrowd_Resolve (crowd, alone, 1, 32, moves) && moves[0].move[0] == 3 && moves[0].move[1] == -2 && moves[0].flags == 0);
		/* A step to nowhere is no step. */
		alone[0].step[0] = NAN;
		assert (NavCrowd_Resolve (crowd, alone, 1, 32, moves) && moves[0].move[0] == 0 && moves[0].move[1] == 0 && moves[0].flags == NAV_MOVE_CHANGED);
	}

	/* Standing bodies that overlap. Two of radius 8, 10 apart, overlap by 6:
	 * the first moves away by half of that, and the second by half of the 3
	 * it then finds. A third, clear of both, stays. */
	nav_body_t pair[3] = {BODY (0, 0, 0, 8), BODY (10, 0, 0, 8), BODY (100, 0, 0, 8)};
	memset (moves, 0x7f, sizeof (moves));
	assert (NavCrowd_Resolve (crowd, pair, 3, 32, moves));
	assert (fabsf (moves[0].move[0] + 3) < 1e-5f && moves[0].move[1] == 0 && fabsf (moves[1].move[0] - 1.5f) < 1e-5f && moves[1].move[1] == 0);
	assert (moves[0].flags == NAV_MOVE_CHANGED && moves[1].flags == NAV_MOVE_CHANGED && moves[2].move[0] == 0 && moves[2].move[1] == 0 && moves[2].flags == 0);
	assert (fabsf (NavCrowd_Deepest (crowd) - 6) < 1e-5f);
	/* Across the line between two cells of the grid, and diagonally. */
	nav_body_t across[2] = {BODY (15, 15, 0, 8), BODY (21, 23, 0, 8)};
	assert (NavCrowd_Resolve (crowd, across, 2, 32, moves));
	assert (fabsf (moves[0].move[0] + 1.8f) < 1e-4f && fabsf (moves[0].move[1] + 2.4f) < 1e-4f && fabsf (moves[1].move[0] - 0.9f) < 1e-4f && fabsf (moves[1].move[1] - 1.2f) < 1e-4f);
	/* Unequal bodies meet where their radii add up. */
	nav_body_t unequal[2] = {BODY (0, 0, 0, 4), BODY (9, 0, 0, 8)};
	assert (NavCrowd_Resolve (crowd, unequal, 2, 32, moves) && fabsf (moves[0].move[0] + 1.5f) < 1e-5f && fabsf (moves[1].move[0] - 0.75f) < 1e-5f);
	/* A small body in a large one, listed after it: found, though the cells
	 * are sized by the larger. */
	nav_body_t small[2] = {BODY (0, 0, 0, 8), BODY (8.5f, 0, 0, 1)};
	assert (NavCrowd_Resolve (crowd, small, 2, 32, moves) && fabsf (moves[0].move[0] + 0.25f) < 1e-5f && fabsf (moves[1].move[0] - 0.125f) < 1e-5f);
	/* Specks far out: the cells stay within what an int holds. */
	nav_body_t speck[2] = {BODY (9e6f, 0, 0, 1e-6f), BODY (-9e6f, 0, 0, 1e-6f)};
	assert (NavCrowd_Resolve (crowd, speck, 2, 32, moves) && moves[0].move[0] == 0 && moves[1].move[0] == 0 && moves[0].flags == 0);
	/* Touching, or as good as: left alone. */
	nav_body_t touching[2] = {BODY (0, 0, 0, 8), BODY (15.995f, 0, 0, 8)};
	assert (NavCrowd_Resolve (crowd, touching, 2, 32, moves) && moves[0].move[0] == 0 && moves[0].flags == 0 && moves[1].flags == 0 && NavCrowd_Deepest (crowd) == 0);
	touching[1].position[0] = 15.98f;
	assert (NavCrowd_Resolve (crowd, touching, 2, 32, moves) && fabsf (moves[0].move[0] + 0.01f) < 1e-4f && moves[1].move[0] >= 0);
	/* One above the other on different floors: they do not meet. */
	nav_body_t storeys[2] = {BODY (0, 0, 0, 8), BODY (2, 0, 128, 8)};
	assert (NavCrowd_Resolve (crowd, storeys, 2, 32, moves) && moves[0].move[0] == 0 && moves[1].move[0] == 0);
	storeys[1].position[2] = 30;
	assert (NavCrowd_Resolve (crowd, storeys, 2, 32, moves) && moves[0].move[0] < 0 && moves[1].move[0] > 0);
	storeys[1].position[2] = -30;
	assert (NavCrowd_Resolve (crowd, storeys, 2, 32, moves) && moves[0].move[0] < 0 && moves[1].move[0] > 0);
	/* A body without a radius is nobody's neighbour, nor one that is nowhere. */
	nav_body_t ghost[3] = {BODY (0, 0, 0, 8), BODY (2, 0, 0, 0), BODY (NAN, 0, 0, 8)};
	assert (NavCrowd_Resolve (crowd, ghost, 3, 32, moves) && moves[0].move[0] == 0 && moves[1].move[0] == 0 && moves[2].move[0] == 0);
	/* On the very same spot: the first goes its radius some way, and the
	 * second half of what is left, the other way. */
	nav_body_t same[2] = {BODY (5, 5, 0, 8), BODY (5, 5, 0, 8)};
	assert (NavCrowd_Resolve (crowd, same, 2, 32, moves));
	assert (fabsf (hypotf (moves[0].move[0], moves[0].move[1]) - 8) < 1e-4f && fabsf (moves[0].move[0] + moves[1].move[0] * 2) < 1e-4f && fabsf (moves[0].move[1] + moves[1].move[1] * 2) < 1e-4f);
	/* Listed the other way round they part along the same line. */
	{
		nav_move_t first[2];
		memcpy (first, moves, sizeof (first));
		nav_body_t three[3] = {BODY (90, 90, 0, 8), BODY (5, 5, 0, 8), BODY (5, 5, 0, 8)};
		assert (NavCrowd_Resolve (crowd, three, 3, 32, moves) && fabsf (hypotf (moves[1].move[0], moves[1].move[1]) - 8) < 1e-4f);
		assert (fabsf (moves[1].move[0] * first[0].move[1] - moves[1].move[1] * first[0].move[0]) > 1); /* another pair, another line */
	}
	/* However many push, a body moves no further than its radius at once. */
	nav_body_t pressed[5] = {BODY (0, 0, 0, 8), BODY (-1, 0, 0, 8), BODY (-1, 1, 0, 8), BODY (-1, -1, 0, 8), BODY (-2, 0, 0, 8)};
	assert (NavCrowd_Resolve (crowd, pressed, 5, 32, moves) && fabsf (hypotf (moves[0].move[0], moves[0].move[1]) - 8) < 1e-4f && moves[0].move[0] > 7);

	/* A pile: 400 bodies thrown into a square too small for them spread
	 * until none overlaps by more than a tenth of a radius. */
	enum { PILE = 400 };
	static nav_body_t pile[PILE];
	static nav_move_t pile_moves[PILE];
	for (int i = 0; i < PILE; ++i) pile[i] = (nav_body_t)BODY (Random (0, 60), Random (0, 60), 0, 6);
	uint32_t pairs, pairs_before;
	const float before = Overlap (pile, PILE, &pairs_before);
	int steps = 0;
	float deepest = before;
	while (deepest > 0.6f && steps < 400)
	{
		Tick (crowd, pile, PILE, pile_moves);
		for (int i = 0; i < PILE; ++i) assert (hypotf (pile_moves[i].move[0], pile_moves[i].move[1]) <= 6.001f);
		deepest = Overlap (pile, PILE, &pairs);
		++steps;
	}
	assert (before > 11 && pairs_before > 2000 && deepest <= 0.6f && steps < 400);
	printf ("pile of %d: deepest overlap %.1f in %u pairs, down to %.2f in %u pairs after %d steps\n", PILE, before, pairs_before, deepest, pairs, steps);
	/* What the last call reports is what is there. */
	assert (NavCrowd_Resolve (crowd, pile, PILE, 32, pile_moves) && fabsf (NavCrowd_Deepest (crowd) - deepest) < 1e-3f);

	/* Two after the same gap, 5 wide: the one listed first has it, and the
	 * other, with nowhere left to go, is held. Neither is in the other. */
	{
		nav_body_t gap[2] = {WALKER (0, 0, 4, 5, 0), WALKER (13, 0, 4, -5, 0)};
		assert (NavCrowd_Resolve (crowd, gap, 2, 32, moves) && moves[0].move[0] == 5 && moves[0].flags == 0);
		assert (moves[1].move[0] == 0 && moves[1].flags == (NAV_MOVE_CHANGED | NAV_MOVE_HELD));
		nav_body_t turned[2] = {gap[1], gap[0]};
		assert (NavCrowd_Resolve (crowd, turned, 2, 32, moves) && moves[0].move[0] == -5 && moves[0].flags == 0 && moves[1].move[0] == 0);
		/* One that has moved out of its cell of the grid is found where it went. */
		nav_body_t crossed[2] = {WALKER (7, 0, 4, 5, 0), WALKER (20, 0, 4, -5, 0)};
		assert (NavCrowd_Resolve (crowd, crossed, 2, 32, moves) && moves[0].move[0] == 5 && moves[1].move[0] == 0 && (moves[1].flags & NAV_MOVE_HELD));
		nav_body_t far_cell[3] = {WALKER (7, 0, 4, 9, 0), WALKER (15, 20, 4, 0, 0), WALKER (30, 0, 4, -8, 0)};
		assert (NavCrowd_Resolve (crowd, far_cell, 3, 32, moves) && moves[0].move[0] == 9 && fabsf (moves[2].move[0] + 6) < 1e-4f);
	}

	/* A walker and someone standing in its way, 24 clear of it: four whole
	 * steps of 5, then the 4 that are left and half of the rest to its
	 * right, since straight ahead is taken. The stander is never moved. */
	{
		nav_body_t two[2] = {WALKER (0, 0, 8, 5, 0), STANDER (40, 0, 8)};
		for (int tick = 0; tick < 4; ++tick)
		{
			Tick (crowd, two, 2, moves);
			assert (moves[0].move[0] == 5 && moves[0].move[1] == 0 && moves[0].flags == 0 && moves[1].flags == 0);
		}
		Tick (crowd, two, 2, moves);
		assert (fabsf (moves[0].move[0] - 4) < 1e-4f && fabsf (moves[0].move[1] + 0.5f) < 1e-4f && moves[0].flags == NAV_MOVE_CHANGED && moves[1].flags == 0);
		/* And on round it, never into it, until it is past and walks on as before. */
		float nearest = Apart (&two[0], &two[1]), furthest_right = 0;
		int	  ticks = 0;
		for (; ticks < 60 && !(two[0].position[0] > 60 && moves[0].flags == 0); ++ticks)
		{
			Tick (crowd, two, 2, moves);
			assert (moves[1].flags == 0 && moves[1].move[0] == 0 && moves[1].move[1] == 0 && two[1].position[0] == 40 && two[1].position[1] == 0);
			assert (!(moves[0].flags & NAV_MOVE_HELD));
			if (Apart (&two[0], &two[1]) < nearest) nearest = Apart (&two[0], &two[1]);
			if (two[0].position[1] < furthest_right) furthest_right = two[0].position[1];
		}
		assert (ticks < 30 && nearest > 15.98f && furthest_right < -15.9f && furthest_right > -17.5f && two[0].position[1] == furthest_right);
		/* The same met off its middle: round the nearer side, which is its left here. */
		nav_body_t off[2] = {WALKER (0, 3, 8, 5, 0), STANDER (40, 0, 8)};
		nearest = 100;
		for (ticks = 0; ticks < 60 && off[0].position[0] < 60; ++ticks)
		{
			Tick (crowd, off, 2, moves);
			if (Apart (&off[0], &off[1]) < nearest) nearest = Apart (&off[0], &off[1]);
		}
		assert (ticks < 30 && nearest > 15.98f && off[0].position[1] > 15.9f && off[1].position[0] == 40 && off[1].position[1] == 0);
		/* Someone not on its way, though near, costs it nothing. */
		nav_body_t beside[2] = {WALKER (0, 16.5f, 8, 5, 0), STANDER (3, 0, 8)};
		Tick (crowd, beside, 2, moves);
		assert (moves[0].move[0] == 5 && moves[0].move[1] == 0 && moves[0].flags == 0);
		/* Nor someone behind it. One it stands in sends it on by half of that. */
		nav_body_t behind[2] = {WALKER (0, 0, 8, 5, 0), STANDER (-16, 0, 8)};
		assert (NavCrowd_Resolve (crowd, behind, 2, 32, moves) && moves[0].move[0] == 5 && moves[0].flags == 0);
		behind[1].position[0] = -15;
		assert (NavCrowd_Resolve (crowd, behind, 2, 32, moves) && fabsf (moves[0].move[0] - 5.5f) < 1e-5f && moves[0].flags == NAV_MOVE_CHANGED);
		assert (moves[1].move[0] == 0 && moves[1].flags == 0);
		/* Nor someone on another floor. */
		nav_body_t below[2] = {WALKER (0, 0, 8, 5, 0), {{17, 0, 64}, 8, {0, 0}, NAV_BODY_SETTLED}};
		assert (NavCrowd_Resolve (crowd, below, 2, 32, moves) && moves[0].move[0] == 5 && moves[0].flags == 0);
	}

	/* Met well off its middle, 12 to the left of the step's line: the step
	 * is cut where the two touch, and the rest of it goes along the other's
	 * side at the pace it leans by, which here is more than half. */
	{
		nav_body_t lean[2] = {WALKER (0, 0, 8, 10, 0), STANDER (20, 12, 8)};
		assert (NavCrowd_Resolve (crowd, lean, 2, 32, moves) && moves[0].flags == NAV_MOVE_CHANGED);
		assert (fabsf (moves[0].move[0] - 9.74494f) < 1e-3f && fabsf (moves[0].move[1] + 0.28922f) < 1e-3f);
		/* Going round is cut short too, by whoever is in the way of that,
		 * measured from where the step was stopped: 4 on, then 1.5 of the 3
		 * it would go to the right. */
		nav_body_t pocket[3] = {WALKER (0, 0, 8, 10, 0), STANDER (20, 0, 8), STANDER (4, -17.5f, 8)};
		assert (NavCrowd_Resolve (crowd, pocket, 3, 32, moves) && moves[0].flags == NAV_MOVE_CHANGED);
		assert (fabsf (moves[0].move[0] - 4) < 1e-4f && fabsf (moves[0].move[1] + 1.5f) < 1e-4f);
		/* A body pushed on from behind steps from where the push leaves
		 * it: half a unit on, then 3.5 to the one ahead, and half of the 1.5
		 * left to the right. */
		nav_body_t shoved[3] = {WALKER (0, 0, 8, 5, 0), BODY (-15, 0, 0, 8), STANDER (20, 0, 8)};
		assert (NavCrowd_Resolve (crowd, shoved, 3, 32, moves) && fabsf (moves[0].move[0] - 4) < 1e-4f && fabsf (moves[0].move[1] + 0.75f) < 1e-4f);
		assert (moves[2].flags == 0);
	}

	/* Bodies of very different sizes are kept apart by size, and meet all
	 * the same: a small one stops at a large one's side and goes round, a
	 * large one at a small one's, and a small one standing in the edge of a
	 * large one, many of its own widths from the large one's middle, is
	 * moved out. */
	{
		nav_body_t small_at_large[2] = {WALKER (0, 0, 2, 3, 0), STANDER (40, 0, 36)};
		assert (NavCrowd_Resolve (crowd, small_at_large, 2, 32, moves) && fabsf (moves[0].move[0] - 2) < 1e-4f && fabsf (moves[0].move[1] + 0.5f) < 1e-4f);
		assert (moves[1].flags == 0);
		nav_body_t large_at_small[2] = {WALKER (0, 0, 36, 3, 0), STANDER (40, 0, 2)};
		assert (NavCrowd_Resolve (crowd, large_at_small, 2, 32, moves) && fabsf (moves[0].move[0] - 2) < 1e-4f && fabsf (moves[0].move[1] + 0.5f) < 1e-4f);
		nav_body_t in_edge[3] = {BODY (0, 37.5f, 0, 2), BODY (0, 0, 0, 36), BODY (-37.5f, 0, 0, 2)};
		assert (NavCrowd_Resolve (crowd, in_edge, 3, 32, moves) && moves[0].move[0] == 0 && fabsf (moves[0].move[1] - 0.25f) < 1e-4f);
		assert (fabsf (moves[1].move[0] - 0.25f) < 1e-4f && fabsf (moves[1].move[1] + 0.125f) < 1e-4f && moves[2].move[0] < -0.1f);
		/* Sizes further apart than there are grids for: the smallest share
		 * the finest, and nothing is missed. */
		nav_body_t far_apart[3] = {BODY (0, 1000.5f, 0, 1), BODY (0, 0, 0, 1000), BODY (1000.5f, 0, 0, 1)};
		assert (NavCrowd_Resolve (crowd, far_apart, 3, 32, moves) && fabsf (moves[0].move[1] - 0.25f) < 1e-3f && moves[2].move[0] > 0.1f);
		/* A pile of 300, from 2 to 16 in radius, comes apart. */
		enum { MIXED = 300 };
		static nav_body_t heap[MIXED];
		static nav_move_t heap_moves[MIXED];
		for (int i = 0; i < MIXED; ++i) heap[i] = (nav_body_t)BODY (Random (0, 120), Random (0, 120), 0, Random (2, 16));
		uint32_t	left, start;
		const float first = Overlap (heap, MIXED, &start);
		float		deepest = first;
		int			steps = 0;
		for (; deepest > 0.6f && steps < 600; ++steps)
		{
			Tick (crowd, heap, MIXED, heap_moves);
			deepest = Overlap (heap, MIXED, &left);
		}
		printf ("pile of %d of mixed sizes: deepest overlap %.1f in %u pairs, down to %.2f in %u pairs after %d steps\n", MIXED, first, start, deepest, left, steps);
		assert (first > 20 && start > 1000 && deepest <= 0.6f && steps < 600);
		/* What a call reports is what it found as it went: the deepest
		 * there was, or a little more where one body was moved into another. */
		assert (NavCrowd_Resolve (crowd, heap, MIXED, 32, heap_moves) && NavCrowd_Deepest (crowd) > deepest - 1e-3f && NavCrowd_Deepest (crowd) < deepest * 1.5f);
	}

	/* A body asleep is in the way like any other, and is left as it is:
	 * not pushed out of one it stands in, and its step not made. */
	{
		nav_body_t sleeper[3] = {WALKER (0, 0, 8, 5, 0), {{18, 0, 0}, 8, {3, 3}, NAV_BODY_SETTLED | NAV_BODY_ASLEEP}, BODY (28, 0, 0, 8)};
		assert (NavCrowd_Resolve (crowd, sleeper, 3, 32, moves) && fabsf (moves[0].move[0] - 2) < 1e-5f && fabsf (moves[0].move[1] + 1.5f) < 1e-5f);
		assert (moves[1].move[0] == 0 && moves[1].move[1] == 0 && moves[1].flags == 0 && fabsf (moves[2].move[0] - 3) < 1e-5f && moves[2].flags == NAV_MOVE_CHANGED);
	}

	/* Shut in: someone ahead and someone on the side it would go round by.
	 * It is held, and stays where it is. */
	{
		nav_body_t shut[3] = {WALKER (0, 0, 8, 5, 0), STANDER (16, 0, 8), STANDER (0, -16, 8)};
		assert (NavCrowd_Resolve (crowd, shut, 3, 32, moves));
		assert (moves[0].flags == (NAV_MOVE_CHANGED | NAV_MOVE_HELD) && moves[0].move[0] == 0 && moves[0].move[1] == 0 && moves[1].flags == 0 && moves[2].flags == 0);
		/* With the side open it is not held: it goes round. */
		shut[2].position[1] = -40;
		assert (NavCrowd_Resolve (crowd, shut, 3, 32, moves) && moves[0].flags == NAV_MOVE_CHANGED && moves[0].move[0] == 0 && fabsf (moves[0].move[1] + 2.5f) < 1e-5f);
		/* Left with a fifth of its step it is held, and does not take it; a third it takes. */
		nav_body_t fifth[3] = {WALKER (0, 0, 8, 5, 0), STANDER (17, 0, 8), STANDER (1, -16, 8)};
		assert (NavCrowd_Resolve (crowd, fifth, 3, 32, moves) && moves[0].flags == (NAV_MOVE_CHANGED | NAV_MOVE_HELD) && moves[0].move[0] == 0 && moves[0].move[1] == 0);
		fifth[1].position[0] = 17.7f;
		fifth[2].position[0] = 1.7f;
		assert (NavCrowd_Resolve (crowd, fifth, 3, 32, moves) && moves[0].flags == NAV_MOVE_CHANGED && fabsf (moves[0].move[0] - 1.7f) < 1e-4f);
	}

	/* Behind a body that is on the move a body waits: as far as that body
	 * stands now and no further, and not round it. */
	{
		nav_body_t file[2] = {WALKER (0, 0, 8, 5, 0), WALKER (19, 0, 8, 5, 0)};
		assert (NavCrowd_Resolve (crowd, file, 2, 32, moves) && fabsf (moves[0].move[0] - 3) < 1e-5f && moves[0].move[1] == 0 && moves[0].flags == NAV_MOVE_CHANGED);
		assert (moves[1].move[0] == 5 && moves[1].flags == 0);
		file[1].position[0] = 16;
		assert (NavCrowd_Resolve (crowd, file, 2, 32, moves) && moves[0].move[0] == 0 && moves[0].move[1] == 0 && moves[0].flags == (NAV_MOVE_CHANGED | NAV_MOVE_HELD));
		/* Once that body has settled, round it. */
		file[1].flags = NAV_BODY_SETTLED;
		assert (NavCrowd_Resolve (crowd, file, 2, 32, moves) && moves[0].move[0] == 0 && fabsf (moves[0].move[1] + 2.5f) < 1e-5f && moves[0].flags == NAV_MOVE_CHANGED);
		/* A faster one closes up behind a slower and then keeps its pace, in
		 * file, a step of the slower one's behind it. */
		nav_body_t race[2] = {WALKER (0, 0, 8, 3, 0), WALKER (20, 0, 8, 1, 0)};
		float	   nearest = 100;
		for (int tick = 0; tick < 40; ++tick)
		{
			Tick (crowd, race, 2, moves);
			assert (moves[1].move[0] == 1 && moves[1].move[1] == 0 && moves[1].flags == 0 && moves[0].move[1] == 0);
			if (Apart (&race[0], &race[1]) < nearest) nearest = Apart (&race[0], &race[1]);
		}
		assert (nearest > 15.98f && fabsf (race[1].position[0] - 60) < 1e-3f && fabsf (race[0].position[0] - 43) < 1e-2f && fabsf (moves[0].move[0] - 1) < 1e-3f);
		/* When the slower one stops for good, the faster goes round and on. */
		race[1].step[0] = 0;
		race[1].flags = NAV_BODY_SETTLED;
		int ticks = 0;
		for (; ticks < 60 && race[0].position[0] < 80; ++ticks)
		{
			Tick (crowd, race, 2, moves);
			assert (moves[1].flags == 0 && race[1].position[1] == 0);
			if (Apart (&race[0], &race[1]) < nearest) nearest = Apart (&race[0], &race[1]);
		}
		assert (ticks < 30 && nearest > 15.98f && race[0].position[1] < -15.9f);
	}

	/* Two walking at each other stop face to face, each held by the other.
	 * A held body counts as settled a tick later, as the caller has it, and
	 * so each goes round the other by its right, and they walk on. */
	{
		nav_body_t meet[2] = {WALKER (0, 0, 8, 2, 0), WALKER (40, 0, 8, -2, 0)};
		float	   nearest = 100;
		int		   ticks = 0, held = 0;
		for (; ticks < 200 && !(meet[0].position[0] > 60 && meet[1].position[0] < -20); ++ticks)
		{
			Tick (crowd, meet, 2, moves);
			for (int i = 0; i < 2; ++i)
			{
				meet[i].flags = moves[i].flags & NAV_MOVE_HELD ? NAV_BODY_SETTLED : 0;
				held += (moves[i].flags & NAV_MOVE_HELD) != 0;
			}
			if (Apart (&meet[0], &meet[1]) < nearest) nearest = Apart (&meet[0], &meet[1]);
		}
		assert (ticks < 120 && held >= 2 && nearest > 15.5f && meet[0].position[1] < -7 && meet[1].position[1] > 7);
		printf ("two head on: past each other in %d ticks, held for %d, never nearer than %.2f\n", ticks, held, nearest);
	}

	/* A long step is cut short as a short one is, as far as four cells out;
	 * a body further off than that is not seen until the step is done. */
	{
		nav_body_t leap[2] = {WALKER (0, 0, 4, 30, 0), STANDER (28, 0, 4)};
		assert (NavCrowd_Resolve (crowd, leap, 2, 32, moves) && fabsf (moves[0].move[0] - 20) < 1e-3f && fabsf (moves[0].move[1] + 5) < 1e-3f);
		leap[0].step[0] = -30;
		leap[1].position[0] = -28;
		assert (NavCrowd_Resolve (crowd, leap, 2, 32, moves) && fabsf (moves[0].move[0] + 20) < 1e-3f && fabsf (moves[0].move[1] - 5) < 1e-3f);
		nav_body_t up[2] = {WALKER (0, 0, 4, 0, 30), STANDER (0, 28, 4)};
		assert (NavCrowd_Resolve (crowd, up, 2, 32, moves) && fabsf (moves[0].move[1] - 20) < 1e-3f && fabsf (moves[0].move[0] - 5) < 1e-3f);
		nav_body_t far[2] = {WALKER (0, 0, 4, 100, 0), STANDER (60, 0, 4)};
		assert (NavCrowd_Resolve (crowd, far, 2, 32, moves) && moves[0].move[0] == 100 && moves[0].flags == 0);
		/* A step out of all bounds is made as asked, and is in nobody's way after. */
		nav_body_t gone[3] = {WALKER (0, 0, 4, 1e30f, -1e30f), WALKER (40, 0, 4, 0, 3e9f), WALKER (20, 0, 4, 1, 0)};
		assert (NavCrowd_Resolve (crowd, gone, 3, 32, moves) && moves[0].move[0] == 1e30f && moves[1].move[1] == 3e9f && moves[2].move[0] == 1 && moves[2].flags == 0);
	}

	/* A crowd after one spot: 600 bodies from all round walk to the middle,
	 * where those within 20 of it stop. They end as a disc of standing
	 * bodies, not a heap: nearly all settled, none far in another, and the
	 * disc no smaller than they need and not much larger. */
	{
		enum { MANY = 600 };
		static nav_body_t many[MANY];
		static nav_move_t many_moves[MANY];
		static float	  speed[MANY];
		for (int i = 0; i < MANY; ++i)
		{
			const float angle = Random (0, 6.2831853f), distance = Random (150, 700);
			many[i] = (nav_body_t)BODY (cosf (angle) * distance, sinf (angle) * distance, 0, 6);
			speed[i] = Random (2, 5);
		}
		float		   deepest_ever;
		const uint32_t settled = Gather (crowd, many, many_moves, MANY, 20, speed, 900, &deepest_ever);
		uint32_t	   left;
		const float	   end = Overlap (many, MANY, &left);
		float		   furthest = 0;
		double		   mean = 0;
		for (int i = 0; i < MANY; ++i)
		{
			const float distance = hypotf (many[i].position[0], many[i].position[1]);
			if (distance > furthest) furthest = distance;
			mean += distance / MANY;
		}
		printf ("crowd of %d: %u settled, deepest overlap %.2f at the end and %.2f on the way, furthest %.0f and mean %.0f from the middle\n", MANY, settled, end,
			deepest_ever, furthest, mean);
		/* 600 discs of radius 6 packed as tightly as discs go fill a disc of radius 154, whose mean distance is 103. */
		assert (settled > MANY * 9 / 10 && end < 1.5f && deepest_ever < 3 && mean > 100 && mean < 150 && furthest < 260);
	}

	/* 8192 bodies gathering as that crowd did. */
	{
		enum { CROWD = 8192, TICKS = 200 };
		static nav_body_t many[CROWD];
		static nav_move_t many_moves[CROWD];
		static float	  speed[CROWD];
		for (int i = 0; i < CROWD; ++i)
		{
			many[i] = (nav_body_t)BODY (Random (-1400, 1400), Random (-1400, 1400), 0, 6);
			speed[i] = Random (2, 5);
		}
		float		   deepest_ever;
		const double   began = Now ();
		const uint32_t settled = Gather (crowd, many, many_moves, CROWD, 100, speed, TICKS, &deepest_ever);
		const double   walking = (Now () - began) / TICKS;
		const double   again = Now ();
		const uint32_t later = Gather (crowd, many, many_moves, CROWD, 100, speed, TICKS * 4, &deepest_ever);
		printf ("8192 bodies: %.3f ms a tick walking (%u settled), %.3f ms a tick gathered (%u settled, deepest overlap %.2f)\n", walking, settled,
			(Now () - again) / (TICKS * 4), later, deepest_ever);
	}
	/* The same number in sizes as mixed as the showcase's: most 8 in
	 * radius, a few up to 32. */
	{
		enum { CROWD = 8192, TICKS = 200 };
		static nav_body_t many[CROWD];
		static nav_move_t many_moves[CROWD];
		static float	  speed[CROWD];
		for (int i = 0; i < CROWD; ++i)
		{
			const float lean = powf (Random (0, 1), 16);
			many[i] = (nav_body_t)BODY (Random (-1400, 1400), Random (-1400, 1400), 0, 8 + 24 * lean);
			speed[i] = Random (2, 5);
		}
		float		   deepest_ever;
		const double   began = Now ();
		const uint32_t settled = Gather (crowd, many, many_moves, CROWD, 100, speed, TICKS, &deepest_ever);
		const double   walking = (Now () - began) / TICKS;
		const double   again = Now ();
		const uint32_t later = Gather (crowd, many, many_moves, CROWD, 100, speed, TICKS * 4, &deepest_ever);
		uint32_t	   pairs;
		const float	   end = Overlap (many, 2048, &pairs);
		printf ("8192 bodies of mixed sizes: %.3f ms a tick walking (%u settled), %.3f ms a tick gathered (%u settled, deepest overlap %.2f)\n", walking, settled,
			(Now () - again) / (TICKS * 4), later, deepest_ever);
		/* Thrown down in each other to begin with, they are not in the end. */
		assert (end < 1.0f);
	}
	NavCrowd_Destroy (crowd);
	NavCrowd_Destroy (NULL);
	puts ("PASS: bodies keeping out of each other");
	return 0;
}
