#include "blood_sim.h"

#include <math.h>
#include <string.h>

/* How far off a surface a drop's middle is kept, as a share of its radius. */
#define BLOOD_SITS 0.35f

void Blood_DefaultSettings (blood_settings_t *s)
{
	if (!s) return;
	s->gravity = 800;
	s->lifetime = 20;
	s->fade = 3;
	s->largest = 5;
	s->merge = 0.75f;
	s->run = 9;
	s->hang = 1.2f;
	s->spread = 2.2f;
	s->flatten = 1.25f;
	s->creep = 0.5f;
	s->creep_far = 1.7f;
	s->creep_time = 8;
	s->small = 1.5f;
	s->pools = 2.0f / 3.0f;
}

void Blood_Init (blood_t *blood, blood_drop_t *drops, uint32_t capacity)
{
	if (!blood) return;
	blood->drops = drops;
	blood->capacity = drops ? capacity : 0;
	blood->live = 0;
	if (drops) memset (drops, 0, (size_t)capacity * sizeof (*drops));
}

int Blood_Spawn (blood_t *blood, const float position[3], const float velocity[3], float radius)
{
	if (!blood || !blood->drops || !blood->capacity || !position || !(radius > 0) || !isfinite (radius)) return -1;
	if (!isfinite (position[0] + position[1] + position[2])) return -1;
	int place = -1, oldest = 0;
	for (uint32_t i = 0; i < blood->capacity; ++i)
	{
		const blood_drop_t *d = &blood->drops[i];
		if (d->state == BLOOD_GONE)
		{
			place = (int)i;
			break;
		}
		if (d->age > blood->drops[oldest].age) oldest = (int)i;
	}
	if (place < 0) place = oldest;
	else
		++blood->live;
	blood_drop_t  *d = &blood->drops[place];
	const uint32_t born = d->born + 1;
	memset (d, 0, sizeof (*d));
	d->born = born;
	d->awake = 1;
	d->state = BLOOD_FALLING;
	d->radius = radius;
	for (int k = 0; k < 3; ++k)
	{
		d->position[k] = position[k];
		d->velocity[k] = velocity && isfinite (velocity[k]) ? velocity[k] : 0;
	}
	d->normal[2] = 1;
	return place;
}

static void Blood_Remove (blood_t *blood, blood_drop_t *d)
{
	if (d->state == BLOOD_GONE) return;
	d->state = BLOOD_GONE;
	if (blood->live) --blood->live;
}

/* A number from 0 to 1 for a drop, the same each time it is asked for the
 * same thing of the same drop where it lies: chance that is settled once. */
static float Blood_Chance (const blood_drop_t *d, uint32_t which)
{
	uint32_t h = d->born * 2654435761u ^ (uint32_t)(int32_t)(d->position[0] * 16) * 40503u ^ (uint32_t)(int32_t)(d->position[1] * 16) * 9176u ^ which * 668265263u;
	h ^= h >> 15;
	h *= 2246822519u;
	h ^= h >> 13;
	return (float)(h % 10000u) / 10000.0f;
}

/* A drop has become a pool: whether it goes on spreading, and how far, is settled now. */
static void Blood_Pools (blood_drop_t *d, const blood_settings_t *s)
{
	d->creeps = 0;
	if (s->creep > 0 && s->creep_far > 1 && Blood_Chance (d, 1) < s->creep) d->creeps = 1 + (s->creep_far - 1) * (0.4f + 0.6f * Blood_Chance (d, 2));
}

/* How far a pool reaches from its middle now: out to its width in half a
 * second, the larger the wider for its size, and on from there if it is
 * one that creeps. */
static float Blood_PoolWidth (const blood_settings_t *s, const blood_drop_t *d, float r)
{
	const float wide = (s->spread > 1 ? s->spread : 1) * powf (r, s->flatten > 1 ? s->flatten : 1);
	float		width = r + (wide - r) * (d->held > 0.5f ? 1.0f : d->held * 2);
	if (d->creeps > 1 && s->creep_time > 0 && d->held > 0.5f)
	{
		const float t = (d->held - 0.5f) / s->creep_time, eased = t >= 1 ? 1 : 1 - (1 - t) * (1 - t);
		width *= 1 + (d->creeps - 1) * eased;
	}
	return width > r ? width : r;
}

/* A drop has met something: it stays on it, as what it met lies. */
static void Blood_Land (blood_drop_t *d, const blood_settings_t *s, const float at[3], const float normal[3])
{
	for (int k = 0; k < 3; ++k)
	{
		d->normal[k] = normal[k];
		d->position[k] = at[k] + normal[k] * d->radius * BLOOD_SITS;
		d->velocity[k] = 0;
	}
	d->held = 0;
	d->awake = 1;
	d->state = normal[2] > 0.7f ? BLOOD_POOLED : normal[2] < -0.7f ? BLOOD_HANGING : BLOOD_RUNNING;
	/* Whether a small one spreads or stays a bead is settled as it lands,
	 * by where it landed and which drop it is: the same drop does the same. */
	d->bead = 0;
	d->creeps = 0;
	if (d->state == BLOOD_POOLED)
	{
		d->bead = d->radius < s->small && !(Blood_Chance (d, 0) < s->pools);
		if (!d->bead) Blood_Pools (d, s);
	}
}

/* Two drops are one: as large as both, where the weight of them is, going
 * as the weight of them was going, and as new as the newer. A drop lying on
 * something takes one from the air where it lies. */
static void Blood_Merge (blood_t *blood, const blood_settings_t *s, blood_drop_t *into, blood_drop_t *from)
{
	/* The one that lies takes the one that falls; of two alike, the larger
	 * takes the smaller, and of two the same size the older the newer. */
	if ((into->state == BLOOD_FALLING && from->state != BLOOD_FALLING) ||
		((into->state == BLOOD_FALLING) == (from->state == BLOOD_FALLING) &&
		 (from->radius > into->radius || (from->radius == into->radius && from->age > into->age))))
	{
		blood_drop_t *swap = into;
		into = from;
		from = swap;
	}
	const float a = into->radius * into->radius * into->radius, b = from->radius * from->radius * from->radius, both = a + b;
	const bool	lying = into->state != BLOOD_FALLING;
	for (int k = 0; k < 3; ++k)
	{
		/* What lies on a floor stays in the floor's plane. */
		if (!lying) into->position[k] = (into->position[k] * a + from->position[k] * b) / both;
		into->velocity[k] = lying ? 0 : (into->velocity[k] * a + from->velocity[k] * b) / both;
	}
	if (lying && from->state != BLOOD_FALLING)
	{
		/* Two that lie: between them, each coordinate kept on the surface of the larger. */
		for (int k = 0; k < 3; ++k)
			into->position[k] = (into->position[k] * a + from->position[k] * b) / both;
	}
	float radius = cbrtf (both);
	if (s->largest > 0 && radius > s->largest) radius = s->largest;
	if (lying)
		for (int k = 0; k < 3; ++k)
			into->position[k] += into->normal[k] * (radius - into->radius) * BLOOD_SITS;
	into->radius = radius;
	into->awake = 1; /* larger, it may reach what it did not */
	if (into->state == BLOOD_POOLED)
	{
		/* A bead stays a bead while what it takes in is no pool and it is
		 * still small; else it spreads, from now. */
		const bool was = into->bead;
		into->bead = was && !(from->state == BLOOD_POOLED && !from->bead) && radius < s->small;
		if (was && !into->bead)
		{
			into->held = 0;
			Blood_Pools (into, s);
		}
	}
	if (from->age < into->age) into->age = from->age;
	Blood_Remove (blood, from);
}

/* How far a drop reaches from its middle: a pool as far as it has spread,
 * any other drop its radius. */
static float Blood_Reach (const blood_settings_t *s, const blood_drop_t *d)
{
	return d->state == BLOOD_POOLED && !d->bead ? Blood_PoolWidth (s, d, d->radius) : d->radius;
}

/* Two drops near each other: one if they touch. Nothing draws them together. */
static void Blood_Meet (blood_t *blood, const blood_settings_t *s, blood_drop_t *a, blood_drop_t *b)
{
	const float d[3] = {b->position[0] - a->position[0], b->position[1] - a->position[1], b->position[2] - a->position[2]};
	const float touch = (Blood_Reach (s, a) + Blood_Reach (s, b)) * s->merge;
	if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > touch * touch) return;
	/* A pool on a floor does not take in a drop running down the wall beside it until it reaches the floor. */
	if (a->state != BLOOD_FALLING && b->state != BLOOD_FALLING && a->state != b->state) return;
	Blood_Merge (blood, s, a, b);
}

/* A drop that is doing something: in the air, on a wall, under a ceiling,
 * or a pool that has lately landed or grown. */
static bool Blood_Active (const blood_drop_t *d)
{
	return d->state != BLOOD_POOLED || d->awake;
}

/* A pool that is still getting wider: it may yet reach something. */
static bool Blood_Spreading (const blood_settings_t *s, const blood_drop_t *d)
{
	return !d->bead && d->held < 0.5f + (d->creeps > 1 && s->creep_time > 0 ? s->creep_time : 0);
}

/* The cells of space drops are sorted into: as wide as the furthest two
 * drops of the largest size can be and still have to do with each other. */
#define BLOOD_GRID_HEADS 1024
#define BLOOD_GRID_DROPS 4096
static float Blood_Cell (const blood_settings_t *s)
{
	/* two of the widest pools there can be, touching */
	const float largest = s->largest > 0.5f ? s->largest : 0.5f, spread = s->spread > 1 ? s->spread : 1;
	const float widest = spread * powf (largest, s->flatten > 1 ? s->flatten : 1) * (s->creep > 0 && s->creep_far > 1 ? s->creep_far : 1);
	const float cell = 2 * widest * (s->merge > 0.1f ? s->merge : 0.1f);
	return cell > 4 ? cell : 4;
}

static uint32_t Blood_Hash (int x, int y, int z)
{
	return ((uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u) & (BLOOD_GRID_HEADS - 1);
}

void Blood_Step (blood_t *blood, const blood_settings_t *s, float dt, blood_trace_fn trace, void *user)
{
	if (!blood || !blood->drops || !s || !(dt > 0) || !isfinite (dt)) return;
	if (dt > 0.1f) dt = 0.1f;
	blood_drop_t *drops = blood->drops;
	const uint32_t n = blood->capacity;
	/* They dry up. */
	for (uint32_t i = 0; i < n; ++i)
	{
		if (drops[i].state == BLOOD_GONE) continue;
		drops[i].age += dt;
		drops[i].held += dt;
		if (s->lifetime > 0 && drops[i].age >= s->lifetime) Blood_Remove (blood, &drops[i]);
	}
	/* Those that touch are one. Only a drop that is doing something is looked at, with what is
	 * near it: a floor of pools that lie still costs nothing. What is near
	 * is found by the cell of space it is in. */
	if (n <= BLOOD_GRID_DROPS)
	{
		int32_t		heads[BLOOD_GRID_HEADS], next[BLOOD_GRID_DROPS];
		const float cell = Blood_Cell (s);
		for (uint32_t h = 0; h < BLOOD_GRID_HEADS; ++h)
			heads[h] = -1;
		for (uint32_t i = 0; i < n; ++i)
		{
			if (drops[i].state == BLOOD_GONE) continue;
			const uint32_t h = Blood_Hash ((int)floorf (drops[i].position[0] / cell), (int)floorf (drops[i].position[1] / cell), (int)floorf (drops[i].position[2] / cell));
			next[i] = heads[h];
			heads[h] = (int32_t)i;
		}
		for (uint32_t i = 0; i < n; ++i)
		{
			if (drops[i].state == BLOOD_GONE || !Blood_Active (&drops[i])) continue;
			const int  at[3] = {(int)floorf (drops[i].position[0] / cell), (int)floorf (drops[i].position[1] / cell), (int)floorf (drops[i].position[2] / cell)};
			const float was = drops[i].radius;
			for (int x = -1; x <= 1; ++x)
				for (int y = -1; y <= 1; ++y)
					for (int z = -1; z <= 1 && drops[i].state != BLOOD_GONE; ++z)
						for (int32_t j = heads[Blood_Hash (at[0] + x, at[1] + y, at[2] + z)]; j >= 0 && drops[i].state != BLOOD_GONE; j = next[j])
						{
							if ((uint32_t)j == i || drops[j].state == BLOOD_GONE) continue;
							/* a pair of two that are doing something is met once, from the first of them */
							if (Blood_Active (&drops[j]) && (uint32_t)j < i) continue;
							/* two cells may share a head: only what is really in this one */
							if ((int)floorf (drops[j].position[0] / cell) != at[0] + x || (int)floorf (drops[j].position[1] / cell) != at[1] + y ||
								(int)floorf (drops[j].position[2] / cell) != at[2] + z)
								continue;
							Blood_Meet (blood, s, &drops[i], &drops[j]);
						}
			/* A pool that met nothing it could take in lies still until something comes to it. */
			if (drops[i].state == BLOOD_POOLED && drops[i].radius == was && !Blood_Spreading (s, &drops[i])) drops[i].awake = 0;
		}
	}
	else
		for (uint32_t i = 0; i < n; ++i)
			for (uint32_t j = i + 1; j < n; ++j)
				if (drops[i].state != BLOOD_GONE && drops[j].state != BLOOD_GONE) Blood_Meet (blood, s, &drops[i], &drops[j]);
	for (uint32_t i = 0; i < n; ++i)
	{
		blood_drop_t *d = &drops[i];
		float		  to[3], fraction = 1, normal[3] = {0, 0, 1};
		switch (d->state)
		{
		case BLOOD_FALLING:
			d->velocity[2] -= s->gravity * dt;
			for (int k = 0; k < 3; ++k)
				to[k] = d->position[k] + d->velocity[k] * dt;
			if (trace && trace (user, d->position, to, &fraction, normal) && fraction < 1)
			{
				const float at[3] = {d->position[0] + (to[0] - d->position[0]) * fraction, d->position[1] + (to[1] - d->position[1]) * fraction,
					d->position[2] + (to[2] - d->position[2]) * fraction};
				Blood_Land (d, s, at, normal);
			}
			else
				memcpy (d->position, to, sizeof (to));
			break;
		case BLOOD_RUNNING:
		{
			/* Down the wall: straight down, less what of that goes into the wall. */
			const float into = -d->normal[2];
			float		along[3] = {-d->normal[0] * into, -d->normal[1] * into, -1 - d->normal[2] * into};
			const float length = sqrtf (along[0] * along[0] + along[1] * along[1] + along[2] * along[2]);
			if (length < 1e-4f) break;
			/* A small drop clings; a large one runs. */
			const float pace = s->run * d->radius * d->radius * dt / length;
			for (int k = 0; k < 3; ++k)
				to[k] = d->position[k] + along[k] * pace;
			if (trace && trace (user, d->position, to, &fraction, normal) && fraction < 1)
			{
				/* The floor at the foot of the wall, or a ledge: it lies there. */
				const float at[3] = {d->position[0] + (to[0] - d->position[0]) * fraction, d->position[1] + (to[1] - d->position[1]) * fraction,
					d->position[2] + (to[2] - d->position[2]) * fraction};
				Blood_Land (d, s, at, normal);
				break;
			}
			/* Still on the wall? Past the end of it, it falls. */
			const float behind[3] = {to[0] - d->normal[0] * d->radius * 2, to[1] - d->normal[1] * d->radius * 2, to[2] - d->normal[2] * d->radius * 2};
			memcpy (d->position, to, sizeof (to));
			if (trace && !(trace (user, to, behind, &fraction, normal) && fraction < 1))
			{
				d->state = BLOOD_FALLING;
				d->velocity[0] = d->velocity[1] = 0;
				d->velocity[2] = -s->run * d->radius * d->radius;
			}
			break;
		}
		case BLOOD_HANGING:
			/* The larger it is the sooner it lets go. */
			if (d->held > s->hang / (d->radius > 0.25f ? d->radius : 0.25f))
			{
				d->state = BLOOD_FALLING;
				d->velocity[0] = d->velocity[1] = d->velocity[2] = 0;
				d->position[2] -= d->radius;
			}
			break;
		default:
			break;
		}
	}
}

bool Blood_Shape (const blood_drop_t *d, const blood_settings_t *s, float middle[3], float stretch[3])
{
	if (!d || !s || !middle || !stretch || d->state == BLOOD_GONE) return false;
	/* Drying up, it is smaller. */
	float r = d->radius;
	if (s->fade > 0 && s->lifetime > 0 && d->age > s->lifetime - s->fade) r *= (s->lifetime - d->age) / s->fade;
	if (!(r > 0.02f)) r = 0.02f;
	memcpy (middle, d->position, 3 * sizeof (float));
	stretch[0] = stretch[1] = stretch[2] = r;
	switch (d->state)
	{
	case BLOOD_FALLING:
	{
		/* A little long in the way it falls, when that is up or down. */
		const float fall = fabsf (d->velocity[2]);
		stretch[2] = r * (1 + (fall > 400 ? 0.6f : fall / 400 * 0.6f));
		break;
	}
	case BLOOD_POOLED:
		if (d->bead)
		{
			/* Round still, sat a little into the floor and a little wide for it. */
			stretch[0] = stretch[1] = r * 1.08f;
			stretch[2] = r * 0.8f;
			middle[2] = d->position[2] - d->radius * BLOOD_SITS + stretch[2] * 0.85f;
			break;
		}
	{
		/* As wide as it has spread, and as thin as keeps what is in it: a
		 * large pool is a sheet, not a lens. */
		const float width = Blood_PoolWidth (s, d, r);
		stretch[0] = stretch[1] = width;
		stretch[2] = r * r * r / (width * width);
		if (stretch[2] < 0.03f) stretch[2] = 0.03f;
		/* lying on the floor, not through it */
		middle[2] = d->position[2] - d->radius * BLOOD_SITS + stretch[2] * 0.5f;
		break;
	}
	case BLOOD_RUNNING:
		stretch[2] = r * 1.7f;
		stretch[0] = stretch[1] = r * 0.8f;
		break;
	case BLOOD_HANGING:
		stretch[2] = r * 1.4f;
		break;
	default:
		break;
	}
	return true;
}
