#include "nav_crowd.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Bodies looked at for one body. */
#define MAX_NEIGHBOURS 32
/* Cells looked through along a step, from the one the body stands in. */
#define MAX_CELLS 4
/* Grids, each with cells twice as wide as the one before, for bodies of
 * very different sizes: a body is kept in the finest grid whose cells are as
 * wide as it is, so that a small body among small ones does not look through
 * cells sized for the largest. */
#define MAX_TIERS 6
/* A body is ahead when the way to it is within a right angle of the step by
 * more than this, as a cosine: going along its side is not going into it. */
#define AHEAD 1e-3f
/* An overlap shallower than this is left alone: bodies that stopped where
 * they touch are not moved by what rounding makes of that. */
#define SLOP 0.01f

/* All that is asked of a body when another looks about it, side by side. */
typedef struct
{
	float	 x, y, z; /* where it is now */
	float	 radius;
	int32_t	 cell[2];
	uint32_t next;
	uint16_t flags, tier;
} node_t;

struct nav_crowd_s
{
	/* Bodies in cells of a grid by where they are now, as chains from a
	 * hashed table. */
	uint32_t *heads;
	node_t	 *nodes;
	uint32_t  table, capacity;
	float	  deepest;
	/* Per grid: the width of a cell, one over it, and how many bodies it holds. */
	float	  cell[MAX_TIERS], inverse[MAX_TIERS];
	uint32_t  held[MAX_TIERS];
};

typedef struct
{
	float	 x, y;	/* from the body to the other */
	float	 reach; /* the two radii */
	uint32_t index;
} near_t;

nav_crowd_t *NavCrowd_Create (void)
{
	return calloc (1, sizeof (nav_crowd_t));
}

void NavCrowd_Destroy (nav_crowd_t *crowd)
{
	if (!crowd) return;
	free (crowd->heads);
	free (crowd->nodes);
	free (crowd);
}

float NavCrowd_Deepest (const nav_crowd_t *crowd)
{
	return crowd ? crowd->deepest : 0;
}

static uint32_t Hash (int32_t x, int32_t y, uint32_t tier, uint32_t mask)
{
	return (((uint32_t)x * 73856093u) ^ ((uint32_t)y * 19349663u) ^ (tier * 83492791u)) & mask;
}

/* The cell a coordinate is in, given one over the width of a cell. Positions
 * are kept within what an int holds. */
static int32_t Cell (float v, float inverse)
{
	const float	  scaled = v * inverse;
	const int32_t whole = (int32_t)scaled;
	return whole - (scaled < (float)whole);
}

static void Link (nav_crowd_t *c, uint32_t i)
{
	const uint32_t slot = Hash (c->nodes[i].cell[0], c->nodes[i].cell[1], c->nodes[i].tier, c->table - 1);
	c->nodes[i].next = c->heads[slot];
	c->heads[slot] = i;
}

static void Unlink (nav_crowd_t *c, uint32_t i)
{
	uint32_t *link = &c->heads[Hash (c->nodes[i].cell[0], c->nodes[i].cell[1], c->nodes[i].tier, c->table - 1)];
	while (*link != i)
		link = &c->nodes[*link].next;
	*link = c->nodes[i].next;
}

/* How much of a move from `from` (relative to the body's position) can be
 * made before the body touches one that is ahead of it: 0 to 1. `limit` is
 * the body that stops it, or left alone. */
static float Clip (const near_t *near, uint32_t count, float from_x, float from_y, float move_x, float move_y, uint32_t *limit)
{
	const float a = move_x * move_x + move_y * move_y;
	float		t = 1;
	if (!(a > 0)) return t;
	for (uint32_t k = 0; k < count && t > 0; ++k)
	{
		const float x = near[k].x - from_x, y = near[k].y - from_y;
		const float b = x * move_x + y * move_y, squared = x * x + y * y;
		if (b * b <= AHEAD * AHEAD * squared * a || b <= 0) continue;
		const float c = squared - near[k].reach * near[k].reach;
		float		hit = 0;
		if (c > 0)
		{
			const float d = b * b - a * c;
			if (d <= 0) continue; /* passes it by */
			hit = (b - sqrtf (d)) / a;
		}
		if (hit < t)
		{
			t = hit > 0 ? hit : 0;
			*limit = k;
		}
	}
	return t;
}

bool NavCrowd_Resolve (nav_crowd_t *c, const nav_body_t *bodies, uint32_t count, float level, nav_move_t *moves)
{
	if (!bodies || !moves) return c && !count;
	for (uint32_t i = 0; i < count; ++i)
	{
		const bool good = isfinite (bodies[i].step[0]) && isfinite (bodies[i].step[1]);
		moves[i].move[0] = good ? bodies[i].step[0] : 0;
		moves[i].move[1] = good ? bodies[i].step[1] : 0;
		moves[i].flags = good ? 0 : NAV_MOVE_CHANGED;
	}
	if (!c) return false;
	c->deepest = 0;
	float widest = 0, narrowest = INFINITY;
	for (uint32_t i = 0; i < count; ++i)
		if (bodies[i].radius > 0 && isfinite (bodies[i].radius))
		{
			if (bodies[i].radius > widest) widest = bodies[i].radius;
			if (bodies[i].radius < narrowest) narrowest = bodies[i].radius;
		}
	if (!(widest > 0)) return true;
	/* A grid's cells are as wide as the widest body kept in it, so that two
	 * of its bodies that touch are never further apart than the next cell.
	 * Bodies much of a size share one grid. Otherwise the finest takes those
	 * up to a quarter wider than the narrowest, and the coarsest whatever
	 * is left. No cell is narrower than a hundredth, which keeps the cells
	 * of positions up to ten million within an int. */
	float finest = widest <= narrowest * 1.25f ? widest * 2 : narrowest * 2.5f;
	if (finest < widest * 2 / (float)(1 << (MAX_TIERS - 1))) finest = widest * 2 / (float)(1 << (MAX_TIERS - 1));
	if (finest < 0.01f) finest = 0.01f;
	for (int tier = 0; tier < MAX_TIERS; ++tier)
	{
		c->cell[tier] = finest * (float)(1 << tier);
		c->inverse[tier] = 1 / c->cell[tier];
		c->held[tier] = 0;
	}
	if (count > c->capacity)
	{
		uint32_t table = 64;
		while (table < count * 2 && table < 0x40000000u)
			table *= 2;
		void *heads = realloc (c->heads, (size_t)table * sizeof (*c->heads));
		if (heads) c->heads = heads;
		void *nodes = realloc (c->nodes, (size_t)count * sizeof (*c->nodes));
		if (nodes) c->nodes = nodes;
		if (!heads || !nodes) return false;
		c->table = table;
		c->capacity = count;
	}
	const uint32_t mask = c->table - 1;
	memset (c->heads, 0xff, (size_t)c->table * sizeof (*c->heads));
	for (uint32_t i = 0; i < count; ++i)
	{
		const nav_body_t *b = &bodies[i];
		if (!(b->radius > 0) || !isfinite (b->radius) || !isfinite (b->position[0] + b->position[1] + b->position[2]) || fabsf (b->position[0]) > 1e7f ||
			fabsf (b->position[1]) > 1e7f)
		{
			c->nodes[i].next = i; /* not in the grid */
			continue;
		}
		uint16_t tier = 0;
		while (tier < MAX_TIERS - 1 && b->radius * 2 > c->cell[tier])
			++tier;
		c->nodes[i] = (node_t){b->position[0], b->position[1], b->position[2], b->radius,
			{Cell (b->position[0], c->inverse[tier]), Cell (b->position[1], c->inverse[tier])}, 0, (uint16_t)b->flags, tier};
		++c->held[tier];
		Link (c, i);
	}
	/* One body at a time, each among the others as they are by then. */
	for (uint32_t i = 0; i < count; ++i)
	{
		const nav_body_t *b = &bodies[i];
		if (c->nodes[i].next == i) continue;
		if (b->flags & NAV_BODY_ASLEEP)
		{
			moves[i].move[0] = moves[i].move[1] = 0;
			continue;
		}
		const float step_x = moves[i].move[0], step_y = moves[i].move[1];
		/* Those it could meet: within the two radii of anywhere a push and
		 * its step could take it. In each grid, the cells that such bodies
		 * could be in: as far as its step is long, whichever way it goes
		 * round, and the two radii beyond. */
		const float own = c->cell[c->nodes[i].tier];
		const float length = sqrtf (step_x * step_x + step_y * step_y), span = length < MAX_CELLS * own ? length : MAX_CELLS * own;
		const float range = b->radius + length;
		near_t		near[MAX_NEIGHBOURS];
		uint32_t	seen = 0;
		for (uint32_t tier = 0; tier < MAX_TIERS && seen < MAX_NEIGHBOURS; ++tier)
		{
			if (!c->held[tier]) continue;
			const float	  out = span + b->radius + c->cell[tier] * 0.5f, inverse = c->inverse[tier];
			const int32_t low_x = Cell (b->position[0] - out, inverse), high_x = Cell (b->position[0] + out, inverse);
			const int32_t low_y = Cell (b->position[1] - out, inverse), high_y = Cell (b->position[1] + out, inverse);
			for (int32_t cy = low_y; cy <= high_y && seen < MAX_NEIGHBOURS; ++cy)
				for (int32_t cx = low_x; cx <= high_x && seen < MAX_NEIGHBOURS; ++cx)
					for (uint32_t j = c->heads[Hash (cx, cy, tier, mask)]; j != UINT32_MAX && seen < MAX_NEIGHBOURS; j = c->nodes[j].next)
					{
						const node_t *o = &c->nodes[j];
						/* The chain holds every cell that hashes here. */
						if (j == i || o->cell[0] != cx || o->cell[1] != cy || o->tier != tier || fabsf (o->z - b->position[2]) > level) continue;
						const float x = o->x - b->position[0], y = o->y - b->position[1], reach = b->radius + o->radius;
						if (x * x + y * y >= (reach + range) * (reach + range)) continue;
						near[seen++] = (near_t){x, y, reach, j};
					}
		}
		/* Out of those it stands in: half of each overlap, and the other
		 * takes half of what is left when its turn comes. */
		float sum_x = 0, sum_y = 0;
		for (uint32_t k = 0; k < seen; ++k)
		{
			const float x = -near[k].x, y = -near[k].y;
			const float reach = near[k].reach, squared = x * x + y * y;
			if (squared >= reach * reach) continue;
			const float distance = sqrtf (squared);
			if (reach - distance < SLOP) continue;
			if (reach - distance > c->deepest) c->deepest = reach - distance;
			if (distance < 1e-4f)
			{
				/* On the same spot: apart along a direction that differs
				 * from pair to pair. */
				const uint32_t j = near[k].index, first = i < j ? i : j, second = i < j ? j : i;
				const float	   angle = (float)((first * 2654435761u + second * 40503u) & 0xffffu) * (6.2831853f / 65536.0f);
				sum_x += cosf (angle) * (i < j ? 0.5f : -0.5f) * reach;
				sum_y += sinf (angle) * (i < j ? 0.5f : -0.5f) * reach;
				continue;
			}
			const float overlap = (reach - distance) * 0.5f / distance;
			sum_x += x * overlap;
			sum_y += y * overlap;
		}
		const float pushed = sqrtf (sum_x * sum_x + sum_y * sum_y);
		if (pushed > b->radius)
		{
			sum_x *= b->radius / pushed;
			sum_y *= b->radius / pushed;
		}
		if (sum_x != 0 || sum_y != 0) moves[i].flags |= NAV_MOVE_CHANGED;
		/* Then its step, from where that left it, as far as it can go
		 * before it meets someone. */
		float move_x = step_x, move_y = step_y;
		if (step_x != 0 || step_y != 0)
		{
			uint32_t	limit = UINT32_MAX;
			const float t = Clip (near, seen, sum_x, sum_y, step_x, step_y, &limit);
			if (limit != UINT32_MAX)
			{
				move_x = step_x * t;
				move_y = step_y * t;
				moves[i].flags |= NAV_MOVE_CHANGED;
				/* Behind someone on the move it waits its turn. Round someone
				 * who has stopped it goes with what is left of the step,
				 * turned along their side: the side the step leans to, or
				 * the right when it leans to neither, and not slower than
				 * half of what is left, however squarely they met. */
				if (c->nodes[near[limit].index].flags & NAV_BODY_SETTLED)
				{
					float		rest_x = step_x - move_x, rest_y = step_y - move_y;
					const float rest = sqrtf (rest_x * rest_x + rest_y * rest_y);
					float		away_x = near[limit].x - sum_x - move_x, away_y = near[limit].y - sum_y - move_y;
					const float away = sqrtf (away_x * away_x + away_y * away_y);
					if (away > 1e-6f)
					{
						away_x /= away;
						away_y /= away;
						const float lean = rest_x * away_y - rest_y * away_x;
						const float pace = fabsf (lean) > rest * 0.5f ? fabsf (lean) : rest * 0.5f, side = lean < 0 ? -pace : pace;
						rest_x = away_y * side;
						rest_y = -away_x * side;
					}
					else
					{
						const float x = rest_x;
						rest_x = rest_y * 0.5f;
						rest_y = -x * 0.5f;
					}
					uint32_t	other = UINT32_MAX;
					const float s = Clip (near, seen, sum_x + move_x, sum_y + move_y, rest_x, rest_y, &other);
					move_x += rest_x * s;
					move_y += rest_y * s;
				}
				/* With less than a quarter of its step to be had, it stands:
				 * a crowd that has closed up does not shuffle. */
				if (move_x * move_x + move_y * move_y < 0.0625f * (step_x * step_x + step_y * step_y))
				{
					moves[i].flags |= NAV_MOVE_HELD;
					move_x = move_y = 0;
				}
			}
		}
		moves[i].move[0] = move_x + sum_x;
		moves[i].move[1] = move_y + sum_y;
		if (moves[i].move[0] == 0 && moves[i].move[1] == 0) continue;
		node_t *node = &c->nodes[i];
		node->x = b->position[0] + moves[i].move[0];
		node->y = b->position[1] + moves[i].move[1];
		if (!(fabsf (node->x) <= 1e7f && fabsf (node->y) <= 1e7f))
		{
			/* Gone further than the grid goes: out of everyone's way. */
			Unlink (c, i);
			node->next = i;
			continue;
		}
		const int32_t cx = Cell (node->x, c->inverse[node->tier]), cy = Cell (node->y, c->inverse[node->tier]);
		if (cx != node->cell[0] || cy != node->cell[1])
		{
			Unlink (c, i);
			node->cell[0] = cx;
			node->cell[1] = cy;
			Link (c, i);
		}
	}
	return true;
}
