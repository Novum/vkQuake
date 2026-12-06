/* Smoke, and whatever else hangs in the air: a fluid on a grid. See volume_sim.h. */
#include "volume_sim.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define N	   VOLUME_BLOCK
#define CELLS  VOLUME_CELLS
#define PADDED 1000 /* a block with one more cell on every side */
#define PUFFS  512	/* the most puffs kept for the next step */

/* The cell at x, y, z of a block, and of a padded one. */
#define AT(x, y, z)	 ((x) + (y) * N + (z) * N * N)
#define PAD(x, y, z) (((x) + 1) + ((y) + 1) * 10 + ((z) + 1) * 100)

enum
{
	NONE = -1, /* no block: open air, with nothing in it */
	WALL = -2  /* past the end of a volume of a size: nothing gets in */
};

typedef struct
{
	int32_t at[3];
	/* The blocks about it, itself the fourteenth: an index, NONE or WALL. */
	int32_t beside[27];
	float	thick[CELLS], warm[CELLS], going[3][CELLS]; /* going is in cells a second */
	float	next_thick[CELLS], next_warm[CELLS], next_going[3][CELLS];
	float	press[CELLS], next_press[CELLS], piling[CELLS];
	uint8_t solid[CELLS];
	uint8_t walls[PADDED]; /* its solid cells and those of the blocks beside it */
	bool	walled;		   /* all of it is solid */
	float	thickest;	   /* the thickest any cell of it is */
	float	empty;		   /* seconds it has had nothing in it */
} block_t;

typedef struct
{
	float at[3], radius, thick, warm, going[3], burst;
} puff_t;

struct volume_s
{
	volume_settings_t settings;
	block_t			**blocks; /* those there are, in no order */
	uint32_t		  count;
	uint32_t		 *table; /* a block's place in `blocks` and one more, by where it is; 0 for none */
	uint32_t		  table_size;
	puff_t			  puffs[PUFFS];
	uint32_t		  puff_count;
};

static uint32_t hash_of (const int32_t at[3])
{
	return (uint32_t)at[0] * 73856093u ^ (uint32_t)at[1] * 19349663u ^ (uint32_t)at[2] * 83492791u;
}

/* Where a block is, brought round on the axes that come round. False for a
 * place past the end of an axis that does not. */
static bool place (const volume_t *v, const int32_t at[3], int32_t out[3])
{
	for (int axis = 0; axis < 3; ++axis)
	{
		const int32_t span = v->settings.span[axis];
		out[axis] = at[axis];
		if (span <= 0) continue;
		if (v->settings.round[axis]) out[axis] = ((at[axis] % span) + span) % span;
		else if (at[axis] < 0 || at[axis] >= span)
			return false;
	}
	return true;
}

static int32_t find (const volume_t *v, const int32_t at[3])
{
	int32_t where[3];
	if (!place (v, at, where)) return WALL;
	for (uint32_t slot = hash_of (where) & (v->table_size - 1);; slot = (slot + 1) & (v->table_size - 1))
	{
		const uint32_t entry = v->table[slot];
		if (!entry) return NONE;
		const block_t *b = v->blocks[entry - 1];
		if (b->at[0] == where[0] && b->at[1] == where[1] && b->at[2] == where[2]) return (int32_t)(entry - 1);
	}
}

static void enter (volume_t *v, uint32_t index)
{
	uint32_t slot = hash_of (v->blocks[index]->at) & (v->table_size - 1);
	while (v->table[slot])
		slot = (slot + 1) & (v->table_size - 1);
	v->table[slot] = index + 1;
}

static void rehash (volume_t *v)
{
	memset (v->table, 0, v->table_size * sizeof (*v->table));
	for (uint32_t i = 0; i < v->count; ++i)
		enter (v, i);
}

/* The block at a place, made if it is not there. NULL if there is no room
 * for another, or the place is past the end. */
static block_t *block_at (volume_t *v, const int32_t at[3])
{
	int32_t where[3];
	if (!place (v, at, where)) return NULL;
	const int32_t found = find (v, where);
	if (found >= 0) return v->blocks[found];
	if (v->count >= v->settings.most) return NULL;
	block_t *b = (block_t *)calloc (1, sizeof (*b));
	if (!b) return NULL;
	memcpy (b->at, where, sizeof (b->at));
	if (v->settings.solid)
	{
		uint32_t solid = 0;
		for (int z = 0; z < N; ++z)
			for (int y = 0; y < N; ++y)
				for (int x = 0; x < N; ++x)
				{
					const float point[3] = {((float)(where[0] * N + x) + 0.5f) * v->settings.cell, ((float)(where[1] * N + y) + 0.5f) * v->settings.cell,
						((float)(where[2] * N + z) + 0.5f) * v->settings.cell};
					if (v->settings.solid (v->settings.user, point))
					{
						b->solid[AT (x, y, z)] = 1;
						++solid;
					}
				}
		b->walled = solid == CELLS;
	}
	v->blocks[v->count] = b;
	enter (v, v->count++);
	return b;
}

volume_t *Volume_Create (const volume_settings_t *settings)
{
	if (!settings || !(settings->cell > 0) || !settings->most) return NULL;
	volume_t *v = (volume_t *)calloc (1, sizeof (*v));
	if (!v) return NULL;
	v->settings = *settings;
	if (v->settings.whole)
	{
		/* All of it is there: it has to be of a size on every axis. */
		uint64_t all = 1;
		for (int axis = 0; axis < 3; ++axis)
			all *= v->settings.span[axis] > 0 ? (uint64_t)v->settings.span[axis] : 0;
		if (!all || all > (1u << 20))
		{
			free (v);
			return NULL;
		}
		v->settings.most = (uint32_t)all;
	}
	v->table_size = 64;
	while (v->table_size < v->settings.most * 4)
		v->table_size *= 2;
	v->blocks = (block_t **)calloc (v->settings.most, sizeof (*v->blocks));
	v->table = (uint32_t *)calloc (v->table_size, sizeof (*v->table));
	if (!v->blocks || !v->table)
	{
		Volume_Free (v);
		return NULL;
	}
	if (v->settings.whole)
		for (int32_t z = 0; z < v->settings.span[2]; ++z)
			for (int32_t y = 0; y < v->settings.span[1]; ++y)
				for (int32_t x = 0; x < v->settings.span[0]; ++x)
				{
					const int32_t at[3] = {x, y, z};
					if (!block_at (v, at))
					{
						Volume_Free (v);
						return NULL;
					}
				}
	return v;
}

void Volume_Free (volume_t *v)
{
	if (!v) return;
	if (v->blocks)
		for (uint32_t i = 0; i < v->count; ++i)
			free (v->blocks[i]);
	free (v->blocks);
	free (v->table);
	free (v);
}

void Volume_Clear (volume_t *v)
{
	if (!v) return;
	v->puff_count = 0;
	if (v->settings.whole)
	{
		for (uint32_t i = 0; i < v->count; ++i)
		{
			block_t *b = v->blocks[i];
			memset (b->thick, 0, offsetof (block_t, solid) - offsetof (block_t, thick));
			b->thickest = 0;
		}
		return;
	}
	for (uint32_t i = 0; i < v->count; ++i)
		free (v->blocks[i]);
	v->count = 0;
	memset (v->table, 0, v->table_size * sizeof (*v->table));
}

volume_settings_t *Volume_Settings (volume_t *v)
{
	return &v->settings;
}

bool Volume_Emit (volume_t *v, const float at[3], float radius, float thick, float warm, const float going[3], float burst)
{
	if (!v || v->puff_count >= PUFFS || !(radius > 0) || !isfinite (at[0] + at[1] + at[2] + radius + thick + warm + burst)) return false;
	puff_t *puff = &v->puffs[v->puff_count++];
	memcpy (puff->at, at, sizeof (puff->at));
	puff->radius = radius;
	puff->thick = thick;
	puff->warm = warm;
	puff->burst = burst;
	for (int axis = 0; axis < 3; ++axis)
		puff->going[axis] = going && isfinite (going[axis]) ? going[axis] : 0;
	return true;
}

/* The puffs kept since the last step are put into the cells they reach. A
 * puff puts in as much as a ball of its size holds that thins to its edge,
 * however the cells lie under it and however few they are: a puff smaller
 * than a cell is all in the cells about it. */
static void emit (volume_t *v)
{
	const float cell = v->settings.cell;
	for (uint32_t p = 0; p < v->puff_count; ++p)
	{
		const puff_t *puff = &v->puffs[p];
		/* It reaches at least the cells about the one it is in. */
		const float reach = puff->radius > cell ? puff->radius : cell;
		int32_t		low[3], high[3];
		for (int axis = 0; axis < 3; ++axis)
		{
			low[axis] = (int32_t)floorf ((puff->at[axis] - reach) / cell);
			high[axis] = (int32_t)floorf ((puff->at[axis] + reach) / cell);
		}
		/* First how much of it each cell would have, all told, and then that much of what it holds. */
		float shares = 0;
		for (int pass = 0; pass < 2; ++pass)
		{
			/* A ball that thins to its edge as these do holds 0.838 of its radius cubed. */
			const float full = 0.8378f * puff->radius * puff->radius * puff->radius / (cell * cell * cell);
			const float scale = shares > 1e-6f ? (full / shares < 8.0f ? full / shares : 8.0f) : 0;
			if (pass && scale <= 0) break;
			for (int32_t z = low[2]; z <= high[2]; ++z)
				for (int32_t y = low[1]; y <= high[1]; ++y)
					for (int32_t x = low[0]; x <= high[0]; ++x)
					{
						const float from[3] = {((float)x + 0.5f) * cell - puff->at[0], ((float)y + 0.5f) * cell - puff->at[1], ((float)z + 0.5f) * cell - puff->at[2]};
						const float away = sqrtf (from[0] * from[0] + from[1] * from[1] + from[2] * from[2]);
						if (away >= reach) continue;
						const float	  share = 1.0f - away / reach, much = share * share * (3.0f - 2.0f * share);
						const int32_t at[3] = {x >> 3, y >> 3, z >> 3};
						block_t		 *b = block_at (v, at);
						if (!b || b->walled) continue;
						const int c = AT (x & 7, y & 7, z & 7);
						if (b->solid[c]) continue;
						if (!pass)
						{
							shares += much;
							continue;
						}
						const float put = much * scale;
						b->thick[c] += puff->thick * put;
						b->warm[c] += puff->warm * put;
						for (int axis = 0; axis < 3; ++axis)
						{
							const float out = away > 0.001f ? from[axis] / away * puff->burst : 0;
							b->going[axis][c] += (puff->going[axis] + out) * much / cell;
						}
						if (b->thick[c] > b->thickest) b->thickest = b->thick[c];
						b->empty = 0;
					}
		}
	}
	v->puff_count = 0;
}

/* Each block is told which blocks are about it, and where their walls are. */
static void beside (volume_t *v, block_t *b)
{
	for (int dz = -1; dz <= 1; ++dz)
		for (int dy = -1; dy <= 1; ++dy)
			for (int dx = -1; dx <= 1; ++dx)
			{
				const int32_t at[3] = {b->at[0] + dx, b->at[1] + dy, b->at[2] + dz};
				b->beside[(dx + 1) + (dy + 1) * 3 + (dz + 1) * 9] = find (v, at);
			}
	memset (b->walls, 0, sizeof (b->walls));
	for (int z = 0; z < N; ++z)
		for (int y = 0; y < N; ++y)
			memcpy (b->walls + PAD (0, y, z), b->solid + AT (0, y, z), N);
	static const int face[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
	for (int f = 0; f < 6; ++f)
	{
		const int32_t  other = b->beside[(face[f][0] + 1) + (face[f][1] + 1) * 3 + (face[f][2] + 1) * 9];
		const block_t *from = other >= 0 ? v->blocks[other] : NULL;
		if (!from && other != WALL) continue;
		const int axis = f >> 1, a = (axis + 1) % 3, c = (axis + 2) % 3, here = (f & 1) ? N : -1, there = (f & 1) ? 0 : N - 1;
		for (int j = 0; j < N; ++j)
			for (int i = 0; i < N; ++i)
			{
				int to[3], of[3];
				to[axis] = here;
				to[a] = i;
				to[c] = j;
				of[axis] = there;
				of[a] = i;
				of[c] = j;
				b->walls[PAD (to[0], to[1], to[2])] = from ? from->solid[AT (of[0], of[1], of[2])] : 1;
			}
	}
}

/* A block's cells of one kind with the cells beside them from the blocks
 * about it. Where there is no block there is `open` if `same` is false, or
 * what the block's own cell at the edge has. */
static void pad (const volume_t *v, const block_t *b, size_t field, float out[PADDED], bool same, float open)
{
	const float *own = (const float *)((const char *)b + field);
	for (int z = 0; z < N; ++z)
		for (int y = 0; y < N; ++y)
			memcpy (out + PAD (0, y, z), own + AT (0, y, z), N * sizeof (float));
	static const int face[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
	for (int f = 0; f < 6; ++f)
	{
		const int32_t  other = b->beside[(face[f][0] + 1) + (face[f][1] + 1) * 3 + (face[f][2] + 1) * 9];
		const float	  *from = other >= 0 ? (const float *)((const char *)v->blocks[other] + field) : NULL;
		const int	   axis = f >> 1, a = (axis + 1) % 3, c = (axis + 2) % 3, here = (f & 1) ? N : -1, there = (f & 1) ? 0 : N - 1, edge = (f & 1) ? N - 1 : 0;
		for (int j = 0; j < N; ++j)
			for (int i = 0; i < N; ++i)
			{
				int to[3], of[3];
				to[axis] = here;
				to[a] = i;
				to[c] = j;
				of[a] = i;
				of[c] = j;
				of[axis] = from ? there : edge;
				out[PAD (to[0], to[1], to[2])] = from ? from[AT (of[0], of[1], of[2])] : (same && other != WALL ? own[AT (of[0], of[1], of[2])] : open);
			}
	}
}

/* What is warm goes up, what is thick down, and all of it slows. */
static void push (volume_t *v, block_t *b, float dt)
{
	const volume_settings_t *s = &v->settings;
	const float				 slow = s->drag > 0 ? expf (-dt / s->drag) : 1.0f, up = s->rise * dt / s->cell, down = s->weigh * dt / s->cell;
	for (int c = 0; c < CELLS; ++c)
	{
		if (b->solid[c])
		{
			b->going[0][c] = b->going[1][c] = b->going[2][c] = 0;
			continue;
		}
		/* Fire is far hotter than smoke, and does not go up so many times as fast. */
		const float warm = s->hottest > 0 && b->warm[c] > s->hottest ? s->hottest : b->warm[c];
		b->going[2][c] += warm * up - b->thick[c] * down;
		b->going[0][c] *= slow;
		b->going[1][c] *= slow;
		b->going[2][c] *= slow;
	}
}

/* How each cell turns: kept in next_going, which nothing else needs yet. */
static void turning (volume_t *v, block_t *b)
{
	float u[PADDED], w[PADDED], t[PADDED];
	pad (v, b, offsetof (block_t, going[0]), u, true, 0);
	pad (v, b, offsetof (block_t, going[1]), w, true, 0);
	pad (v, b, offsetof (block_t, going[2]), t, true, 0);
	for (int z = 0; z < N; ++z)
		for (int y = 0; y < N; ++y)
			for (int x = 0; x < N; ++x)
			{
				const int p = PAD (x, y, z), c = AT (x, y, z);
				b->next_going[0][c] = 0.5f * ((t[p + 10] - t[p - 10]) - (w[p + 100] - w[p - 100]));
				b->next_going[1][c] = 0.5f * ((u[p + 100] - u[p - 100]) - (t[p + 1] - t[p - 1]));
				b->next_going[2][c] = 0.5f * ((w[p + 1] - w[p - 1]) - (u[p + 10] - u[p - 10]));
			}
}

/* The turning a grid loses is put back: each cell is pushed about the place
 * near it that turns most. */
static void swirl (volume_t *v, block_t *b, float dt)
{
	float turn[3][PADDED], much[PADDED];
	for (int axis = 0; axis < 3; ++axis)
		pad (v, b, offsetof (block_t, next_going[0]) + (size_t)axis * sizeof (b->next_going[0]), turn[axis], false, 0);
	for (int p = 0; p < PADDED; ++p)
		much[p] = sqrtf (turn[0][p] * turn[0][p] + turn[1][p] * turn[1][p] + turn[2][p] * turn[2][p]);
	const float strength = v->settings.swirl * dt;
	for (int z = 0; z < N; ++z)
		for (int y = 0; y < N; ++y)
			for (int x = 0; x < N; ++x)
			{
				const int c = AT (x, y, z), p = PAD (x, y, z);
				if (b->solid[c]) continue;
				float		toward[3] = {much[p + 1] - much[p - 1], much[p + 10] - much[p - 10], much[p + 100] - much[p - 100]};
				const float length = sqrtf (toward[0] * toward[0] + toward[1] * toward[1] + toward[2] * toward[2]);
				if (length < 1e-5f) continue;
				for (int axis = 0; axis < 3; ++axis)
					toward[axis] /= length;
				const float *about[3] = {turn[0], turn[1], turn[2]};
				b->going[0][c] += strength * (toward[1] * about[2][p] - toward[2] * about[1][p]);
				b->going[1][c] += strength * (toward[2] * about[0][p] - toward[0] * about[2][p]);
				b->going[2][c] += strength * (toward[0] * about[1][p] - toward[1] * about[0][p]);
			}
}

/* How much the going piles up in each cell. Nothing goes into a wall or
 * out of one. */
static void piling (volume_t *v, block_t *b)
{
	float u[PADDED], w[PADDED], t[PADDED];
	pad (v, b, offsetof (block_t, going[0]), u, true, 0);
	pad (v, b, offsetof (block_t, going[1]), w, true, 0);
	pad (v, b, offsetof (block_t, going[2]), t, true, 0);
	for (int z = 0; z < N; ++z)
		for (int y = 0; y < N; ++y)
			for (int x = 0; x < N; ++x)
			{
				const int	   p = PAD (x, y, z), c = AT (x, y, z);
				const uint8_t *wall = b->walls;
				if (wall[p])
				{
					b->piling[c] = 0;
					continue;
				}
				/* Against a wall the going is as much the other way: what is between the two is still. */
				const float east = wall[p + 1] ? -u[p] : u[p + 1], west = wall[p - 1] ? -u[p] : u[p - 1];
				const float north = wall[p + 10] ? -w[p] : w[p + 10], south = wall[p - 10] ? -w[p] : w[p - 10];
				const float top = wall[p + 100] ? -t[p] : t[p + 100], bottom = wall[p - 100] ? -t[p] : t[p - 100];
				b->piling[c] = 0.5f * ((east - west) + (north - south) + (top - bottom));
			}
}

/* One round of finding the push that undoes the piling. */
static void press (volume_t *v, block_t *b)
{
	float q[PADDED];
	pad (v, b, offsetof (block_t, press), q, false, 0);
	const uint8_t *wall = b->walls;
	for (int z = 0; z < N; ++z)
		for (int y = 0; y < N; ++y)
			for (int x = 0; x < N; ++x)
			{
				const int p = PAD (x, y, z), c = AT (x, y, z);
				if (wall[p])
				{
					b->next_press[c] = 0;
					continue;
				}
				const float own = q[p];
				const float sum = (wall[p + 1] ? own : q[p + 1]) + (wall[p - 1] ? own : q[p - 1]) + (wall[p + 10] ? own : q[p + 10]) +
								  (wall[p - 10] ? own : q[p - 10]) + (wall[p + 100] ? own : q[p + 100]) + (wall[p - 100] ? own : q[p - 100]);
				b->next_press[c] = (sum - b->piling[c]) / 6.0f;
			}
}

/* The going gives way to the push. */
static void yield (volume_t *v, block_t *b)
{
	float q[PADDED];
	pad (v, b, offsetof (block_t, press), q, false, 0);
	const uint8_t *wall = b->walls;
	const float	   fastest = v->settings.fastest > 0 ? v->settings.fastest / v->settings.cell : 1e9f;
	for (int z = 0; z < N; ++z)
		for (int y = 0; y < N; ++y)
			for (int x = 0; x < N; ++x)
			{
				const int p = PAD (x, y, z), c = AT (x, y, z);
				if (wall[p]) continue;
				const float own = q[p];
				b->going[0][c] -= 0.5f * ((wall[p + 1] ? own : q[p + 1]) - (wall[p - 1] ? own : q[p - 1]));
				b->going[1][c] -= 0.5f * ((wall[p + 10] ? own : q[p + 10]) - (wall[p - 10] ? own : q[p - 10]));
				b->going[2][c] -= 0.5f * ((wall[p + 100] ? own : q[p + 100]) - (wall[p - 100] ? own : q[p - 100]));
				const float speed = sqrtf (b->going[0][c] * b->going[0][c] + b->going[1][c] * b->going[1][c] + b->going[2][c] * b->going[2][c]);
				if (speed > fastest)
					for (int axis = 0; axis < 3; ++axis)
						b->going[axis][c] *= fastest / speed;
			}
}

/* Each cell takes what was where it has come from. */
static void carry (volume_t *v, block_t *b, float dt)
{
	for (int z = 0; z < N; ++z)
		for (int y = 0; y < N; ++y)
			for (int x = 0; x < N; ++x)
			{
				const int c = AT (x, y, z);
				if (b->solid[c])
				{
					b->next_thick[c] = b->next_warm[c] = 0;
					b->next_going[0][c] = b->next_going[1][c] = b->next_going[2][c] = 0;
					continue;
				}
				float from[3] = {(float)x - b->going[0][c] * dt, (float)y - b->going[1][c] * dt, (float)z - b->going[2][c] * dt};
				int	  low[3];
				float part[3];
				for (int axis = 0; axis < 3; ++axis)
				{
					/* No further than the blocks beside this one. */
					if (from[axis] < -7.5f) from[axis] = -7.5f;
					if (from[axis] > 14.5f) from[axis] = 14.5f;
					low[axis] = (int)floorf (from[axis]);
					part[axis] = from[axis] - (float)low[axis];
				}
				float thick = 0, warm = 0, going[3] = {0, 0, 0}, air = 0, moving = 0;
				for (int corner = 0; corner < 8; ++corner)
				{
					const int	ix = low[0] + (corner & 1), iy = low[1] + ((corner >> 1) & 1), iz = low[2] + (corner >> 2);
					const float weight = ((corner & 1) ? part[0] : 1 - part[0]) * ((corner & 2) ? part[1] : 1 - part[1]) * ((corner & 4) ? part[2] : 1 - part[2]);
					if (weight <= 0) continue;
					const int32_t other = b->beside[((ix + N) >> 3) + ((iy + N) >> 3) * 3 + ((iz + N) >> 3) * 9];
					if (other == WALL) continue;
					if (other == NONE)
					{
						/* Open air: nothing in it, and nothing known of how it goes. */
						air += weight;
						continue;
					}
					const block_t *from_block = v->blocks[other];
					const int	   k = AT (ix & 7, iy & 7, iz & 7);
					if (from_block->solid[k]) continue;
					air += weight;
					moving += weight;
					thick += weight * from_block->thick[k];
					warm += weight * from_block->warm[k];
					going[0] += weight * from_block->going[0][k];
					going[1] += weight * from_block->going[1][k];
					going[2] += weight * from_block->going[2][k];
				}
				/* What came from in a wall came from the rest. */
				b->next_thick[c] = air > 1e-4f ? thick / air : b->thick[c];
				b->next_warm[c] = air > 1e-4f ? warm / air : b->warm[c];
				for (int axis = 0; axis < 3; ++axis)
					b->next_going[axis][c] = moving > 1e-4f ? going[axis] / moving : b->going[axis][c];
			}
}

/* What was carried is what there is; it thins and cools. `kept` makes up
 * for what the carrying lost or made of nothing. */
static void settle (volume_t *v, block_t *b, float dt, float kept)
{
	const float thin = (v->settings.fade > 0 ? expf (-dt / v->settings.fade) : 1.0f) * kept, cool = v->settings.cool > 0 ? expf (-dt / v->settings.cool) : 1.0f;
	float		thickest = 0;
	for (int c = 0; c < CELLS; ++c)
	{
		b->thick[c] = b->next_thick[c] * thin;
		b->warm[c] = b->next_warm[c] * cool;
		if (b->thick[c] > thickest) thickest = b->thick[c];
	}
	memcpy (b->going, b->next_going, sizeof (b->going));
	b->thickest = thickest;
	if (thickest > v->settings.thin) b->empty = 0;
	else
		b->empty += dt;
}

/* A block with something near one of its faces has a block made beyond it. */
static void grow (volume_t *v, const block_t *b)
{
	if (b->thickest <= v->settings.thin) return;
	static const int face[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
	for (int f = 0; f < 6; ++f)
	{
		if (b->beside[(face[f][0] + 1) + (face[f][1] + 1) * 3 + (face[f][2] + 1) * 9] != NONE) continue;
		const int axis = f >> 1, a = (axis + 1) % 3, c = (axis + 2) % 3;
		bool	  near = false;
		for (int depth = 0; depth < 2 && !near; ++depth)
			for (int j = 0; j < N && !near; ++j)
				for (int i = 0; i < N; ++i)
				{
					int of[3];
					of[axis] = (f & 1) ? N - 1 - depth : depth;
					of[a] = i;
					of[c] = j;
					if (b->thick[AT (of[0], of[1], of[2])] > v->settings.thin)
					{
						near = true;
						break;
					}
				}
		if (!near) continue;
		const int32_t at[3] = {b->at[0] + face[f][0], b->at[1] + face[f][1], b->at[2] + face[f][2]};
		block_at (v, at);
	}
}

void Volume_Fill (volume_t *v, volume_fill_t fill, void *user)
{
	if (!v || !fill) return;
	for (uint32_t i = 0; i < v->count; ++i)
	{
		block_t *b = v->blocks[i];
		if (b->walled) continue;
		b->thickest = 0;
		for (int c = 0; c < CELLS; ++c)
		{
			const int32_t cell[3] = {b->at[0] * N + (c & 7), b->at[1] * N + ((c >> 3) & 7), b->at[2] * N + (c >> 6)};
			float		  thick = 0, warm = 0;
			if (!b->solid[c]) fill (user, cell, &thick, &warm);
			b->thick[c] = isfinite (thick) && thick > 0 ? thick : 0;
			b->warm[c] = isfinite (warm) && warm > 0 ? warm : 0;
			if (b->thick[c] > b->thickest) b->thickest = b->thick[c];
		}
		b->empty = 0;
	}
}

void Volume_Step (volume_t *v, float dt)
{
	if (!v || !(dt > 0) || !isfinite (dt)) return;
	emit (v);
	for (uint32_t i = 0; i < v->count; ++i)
		beside (v, v->blocks[i]);
	for (uint32_t i = 0; i < v->count; ++i)
		if (!v->blocks[i]->walled) push (v, v->blocks[i], dt);
	if (v->settings.swirl > 0)
	{
		for (uint32_t i = 0; i < v->count; ++i)
			if (!v->blocks[i]->walled) turning (v, v->blocks[i]);
		for (uint32_t i = 0; i < v->count; ++i)
			if (!v->blocks[i]->walled) swirl (v, v->blocks[i], dt);
	}
	for (uint32_t i = 0; i < v->count; ++i)
		if (!v->blocks[i]->walled) piling (v, v->blocks[i]);
	for (int round = 0; round < v->settings.rounds; ++round)
	{
		for (uint32_t i = 0; i < v->count; ++i)
			if (!v->blocks[i]->walled) press (v, v->blocks[i]);
		for (uint32_t i = 0; i < v->count; ++i)
			memcpy (v->blocks[i]->press, v->blocks[i]->next_press, sizeof (v->blocks[i]->press));
	}
	for (uint32_t i = 0; i < v->count; ++i)
		if (!v->blocks[i]->walled) yield (v, v->blocks[i]);
	for (uint32_t i = 0; i < v->count; ++i)
		if (!v->blocks[i]->walled) carry (v, v->blocks[i], dt);
	/* Carrying takes each cell's from where it came from, and what all the
	 * cells then have between them is not quite what there was: where the
	 * going runs into a wall some is lost. There is as much after as
	 * before, by a little more or less in every cell: no more than one
	 * part in a hundred a step, so that what does leave, into open air
	 * that has no block, is not put back. */
	double before = 0, after = 0;
	for (uint32_t i = 0; i < v->count; ++i)
	{
		const block_t *b = v->blocks[i];
		if (b->walled) continue;
		for (int c = 0; c < CELLS; ++c)
		{
			before += b->thick[c];
			after += b->next_thick[c];
		}
	}
	float kept = after > 1e-9 ? (float)(before / after) : 1.0f;
	if (kept < 0.99f) kept = 0.99f;
	if (kept > 1.01f) kept = 1.01f;
	for (uint32_t i = 0; i < v->count; ++i)
		if (!v->blocks[i]->walled) settle (v, v->blocks[i], dt, kept);
	if (v->settings.whole) return;
	/* Blocks are made where what there is has come near an edge, and given
	 * up where there has been nothing for a while. */
	const uint32_t were = v->count;
	for (uint32_t i = 0; i < were; ++i)
		if (!v->blocks[i]->walled) grow (v, v->blocks[i]);
	bool fewer = false;
	for (uint32_t i = 0; i < v->count;)
	{
		block_t *b = v->blocks[i];
		bool	 wanted = b->empty < v->settings.keep;
		if (b->walled)
		{
			/* A block that is all wall is there for the blocks beside it to
			 * know of: for as long as one of them has something in it. */
			static const int face[6][3] = {{-1, 0, 0}, {1, 0, 0}, {0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
			wanted = false;
			for (int f = 0; f < 6 && !wanted; ++f)
			{
				const int32_t at[3] = {b->at[0] + face[f][0], b->at[1] + face[f][1], b->at[2] + face[f][2]}, other = find (v, at);
				wanted = other >= 0 && !v->blocks[other]->walled && v->blocks[other]->thickest > v->settings.thin;
			}
		}
		if (wanted)
		{
			++i;
			continue;
		}
		free (b);
		v->blocks[i] = v->blocks[--v->count];
		fewer = true;
		/* The places of the rest have changed: they are looked up afresh. */
		rehash (v);
	}
	(void)fewer;
}

uint32_t Volume_BlockCount (const volume_t *v)
{
	return v ? v->count : 0;
}

bool Volume_Block (const volume_t *v, uint32_t index, int32_t at[3], const float **thick, const float **warm)
{
	if (!v || index >= v->count) return false;
	const block_t *b = v->blocks[index];
	if (at) memcpy (at, b->at, sizeof (b->at));
	if (thick) *thick = b->thick;
	if (warm) *warm = b->warm;
	return !b->walled;
}

bool Volume_BlockAt (const volume_t *v, const int32_t at[3], const float **thick, const float **warm)
{
	if (!v) return false;
	const int32_t found = find (v, at);
	return found >= 0 && Volume_Block (v, (uint32_t)found, NULL, thick, warm);
}

/* What is at a place, between the cells about it. */
static void sample (const volume_t *v, const float point[3], float *thick, float *warm, float going[3])
{
	float at[3], part[3];
	int	  low[3];
	for (int axis = 0; axis < 3; ++axis)
	{
		at[axis] = point[axis] / v->settings.cell - 0.5f;
		low[axis] = (int)floorf (at[axis]);
		part[axis] = at[axis] - (float)low[axis];
	}
	float t = 0, w = 0, g[3] = {0, 0, 0};
	for (int corner = 0; corner < 8; ++corner)
	{
		const int	  ix = low[0] + (corner & 1), iy = low[1] + ((corner >> 1) & 1), iz = low[2] + (corner >> 2);
		const float	  weight = ((corner & 1) ? part[0] : 1 - part[0]) * ((corner & 2) ? part[1] : 1 - part[1]) * ((corner & 4) ? part[2] : 1 - part[2]);
		const int32_t where[3] = {ix >> 3, iy >> 3, iz >> 3}, found = find (v, where);
		if (found < 0) continue;
		const block_t *b = v->blocks[found];
		const int	   k = AT (ix & 7, iy & 7, iz & 7);
		t += weight * b->thick[k];
		w += weight * b->warm[k];
		for (int axis = 0; axis < 3; ++axis)
			g[axis] += weight * b->going[axis][k] * v->settings.cell;
	}
	if (thick) *thick = t;
	if (warm) *warm = w;
	if (going) memcpy (going, g, sizeof (g));
}

float Volume_Thick (const volume_t *v, const float point[3])
{
	float thick = 0;
	if (v) sample (v, point, &thick, NULL, NULL);
	return thick;
}

float Volume_Warm (const volume_t *v, const float point[3])
{
	float warm = 0;
	if (v) sample (v, point, NULL, &warm, NULL);
	return warm;
}

void Volume_Going (const volume_t *v, const float point[3], float going[3])
{
	going[0] = going[1] = going[2] = 0;
	if (v) sample (v, point, NULL, NULL, going);
}

uint32_t Volume_Glows (const volume_t *v, float least, volume_glow_t *out, uint32_t room)
{
	if (!v || !out || !room) return 0;
	uint32_t	count = 0;
	const float cell = v->settings.cell, size = cell * cell * cell;
	for (uint32_t i = 0; i < v->count; ++i)
	{
		const block_t *b = v->blocks[i];
		if (b->walled) continue;
		double heat = 0, middle[3] = {0, 0, 0};
		float  warmest = 0;
		for (int c = 0; c < CELLS; ++c)
		{
			const float over = b->warm[c] - least;
			if (!(over > 0)) continue;
			heat += over;
			middle[0] += over * (double)(c & 7);
			middle[1] += over * (double)((c >> 3) & 7);
			middle[2] += over * (double)(c >> 6);
			if (b->warm[c] > warmest) warmest = b->warm[c];
		}
		if (!(heat > 0)) continue;
		volume_glow_t glow;
		for (int axis = 0; axis < 3; ++axis)
			glow.at[axis] = ((float)(b->at[axis] * N) + (float)(middle[axis] / heat) + 0.5f) * cell;
		glow.heat = (float)heat * size;
		glow.warmest = warmest;
		/* Kept in order, the most first; the least falls off the end. */
		uint32_t place = count;
		while (place > 0 && out[place - 1].heat < glow.heat)
			--place;
		if (place >= room) continue;
		const uint32_t last = count < room ? count : room - 1;
		for (uint32_t j = last; j > place; --j)
			out[j] = out[j - 1];
		out[place] = glow;
		if (count < room) ++count;
	}
	return count;
}

double Volume_Amount (const volume_t *v)
{
	double sum = 0;
	if (!v) return 0;
	for (uint32_t i = 0; i < v->count; ++i)
		for (int c = 0; c < CELLS; ++c)
			sum += v->blocks[i]->thick[c];
	return sum * (double)v->settings.cell * (double)v->settings.cell * (double)v->settings.cell;
}

float Volume_Piling (volume_t *v)
{
	float worst = 0;
	if (!v) return 0;
	/* As the step finds it, of the going as it now is. */
	for (uint32_t i = 0; i < v->count; ++i)
		beside (v, v->blocks[i]);
	for (uint32_t i = 0; i < v->count; ++i)
	{
		block_t *b = v->blocks[i];
		if (b->walled) continue;
		float kept[CELLS];
		memcpy (kept, b->piling, sizeof (kept));
		piling (v, b);
		for (int c = 0; c < CELLS; ++c)
			if (fabsf (b->piling[c]) > worst) worst = fabsf (b->piling[c]);
		memcpy (b->piling, kept, sizeof (kept));
	}
	return worst;
}

void Volume_Curls (uint8_t *texels, int size)
{
	const size_t all = (size_t)size * size * size;
	float		*sum = (float *)calloc (all, sizeof (float));
	if (!sum)
	{
		memset (texels, 128, all);
		return;
	}
	uint32_t seed = 0x9e3779b9u;
	float	 weight = 0.5f, least = 1e9f, most = -1e9f;
	for (int period = 4; period <= 32; period *= 2, weight *= 0.5f)
	{
		float *lattice = (float *)malloc ((size_t)period * period * period * sizeof (float));
		if (!lattice) break;
		for (int i = 0; i < period * period * period; ++i)
		{
			seed = seed * 1664525u + 1013904223u;
			lattice[i] = (float)(seed >> 8) / 16777216.0f;
		}
		const float scale = (float)period / (float)size;
		for (int z = 0; z < size; ++z)
			for (int y = 0; y < size; ++y)
				for (int x = 0; x < size; ++x)
				{
					const float at[3] = {(float)x * scale, (float)y * scale, (float)z * scale};
					int			low[3], next[3];
					float		part[3];
					for (int axis = 0; axis < 3; ++axis)
					{
						low[axis] = (int)at[axis] % period;
						part[axis] = at[axis] - floorf (at[axis]);
						part[axis] = part[axis] * part[axis] * (3.0f - 2.0f * part[axis]);
						next[axis] = (low[axis] + 1) % period;
					}
#define LATTICE(i, j, k) lattice[(i) + (j) * period + (k) * period * period]
					const float bottom = (LATTICE (low[0], low[1], low[2]) * (1 - part[0]) + LATTICE (next[0], low[1], low[2]) * part[0]) * (1 - part[1]) +
										 (LATTICE (low[0], next[1], low[2]) * (1 - part[0]) + LATTICE (next[0], next[1], low[2]) * part[0]) * part[1];
					const float top = (LATTICE (low[0], low[1], next[2]) * (1 - part[0]) + LATTICE (next[0], low[1], next[2]) * part[0]) * (1 - part[1]) +
									  (LATTICE (low[0], next[1], next[2]) * (1 - part[0]) + LATTICE (next[0], next[1], next[2]) * part[0]) * part[1];
#undef LATTICE
					sum[(size_t)x + ((size_t)y + (size_t)z * size) * size] += weight * (bottom * (1 - part[2]) + top * part[2]);
				}
		free (lattice);
	}
	for (size_t i = 0; i < all; ++i)
	{
		if (sum[i] < least) least = sum[i];
		if (sum[i] > most) most = sum[i];
	}
	for (size_t i = 0; i < all; ++i)
	{
		const float share = most > least ? (sum[i] - least) / (most - least) : 0.5f;
		texels[i] = (uint8_t)(share * 255.0f + 0.5f);
	}
	free (sum);
}
