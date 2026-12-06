/* Blood as drops: falling, pooling or staying a bead, running down a wall,
 * hanging, becoming one where they touch, and drying up. */
#include "blood_sim.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* A room: a floor at 0, a ceiling at 200, and a wall at x = 100 facing back
 * down x, which may stop short of the floor. */
typedef struct
{
	float wall_from; /* the wall is there from this height up */
} room_t;

static bool Room (void *user, const float from[3], const float to[3], float *fraction, float normal[3])
{
	const room_t *room = user;
	float		  best = 2;
	if (from[2] >= 0 && to[2] < 0)
	{
		best = from[2] / (from[2] - to[2]);
		normal[0] = normal[1] = 0;
		normal[2] = 1;
	}
	if (from[2] <= 200 && to[2] > 200)
	{
		const float hit = (200 - from[2]) / (to[2] - from[2]);
		if (hit < best)
		{
			best = hit;
			normal[0] = normal[1] = 0;
			normal[2] = -1;
		}
	}
	if (from[0] <= 100 && to[0] > 100)
	{
		const float hit = (100 - from[0]) / (to[0] - from[0]), z = from[2] + (to[2] - from[2]) * hit;
		if (hit < best && z >= room->wall_from)
		{
			best = hit;
			normal[0] = -1;
			normal[1] = normal[2] = 0;
		}
	}
	if (best > 1) return false;
	*fraction = best;
	return true;
}

static void Run (blood_t *blood, const blood_settings_t *s, float seconds, room_t *room)
{
	for (float t = 0; t < seconds; t += 1.0f / 72)
		Blood_Step (blood, s, 1.0f / 72, Room, room);
}

int main (void)
{
	blood_settings_t s;
	Blood_DefaultSettings (&s);
	/* Two small drops in three spread into a pool and the rest stay beads;
	 * which do is settled by chance, so until that is what is looked at
	 * every drop pools. */
	const float pooling = s.pools;
	assert (fabsf (pooling - 2.0f / 3.0f) < 1e-6f && s.small == 1.5f);
	s.pools = 1;
	/* And half the pools go on spreading after they land, which is put
	 * aside in the same way. */
	const float creeping = s.creep;
	assert (creeping == 0.5f && s.creep_far == 1.7f && s.creep_time == 8 && s.flatten == 1.25f);
	s.creep = 0;
	blood_drop_t drops[8];
	blood_t		 blood;
	room_t		 room = {0};
	float		 middle[3], stretch[3];
	const float	 still[3] = {0, 0, 0};

	/* A drop let go falls, and lies on the floor where it came down: its
	 * middle a third of its size off the floor. It spreads into a pool in
	 * half a second, more than twice as wide as it was and thin, lying on
	 * the floor and not in it. */
	Blood_Init (&blood, drops, 8);
	const float above[3] = {10, 20, 50};
	assert (Blood_Spawn (&blood, above, still, 1) == 0 && blood.live == 1 && drops[0].state == BLOOD_FALLING && drops[0].born == 1);
	Blood_Step (&blood, &s, 1.0f / 72, Room, &room);
	assert (drops[0].position[2] < 50 && drops[0].velocity[2] < -10 && Blood_Shape (&drops[0], &s, middle, stretch));
	assert (stretch[0] == 1 && stretch[1] == 1 && stretch[2] > 1 && stretch[2] < 1.1f && middle[2] == drops[0].position[2]);
	Run (&blood, &s, 0.3f, &room);
	assert (drops[0].state == BLOOD_FALLING);
	Run (&blood, &s, 0.2f, &room);
	assert (drops[0].state == BLOOD_POOLED && fabsf (drops[0].position[2] - 0.35f) < 1e-4f && drops[0].position[0] == 10 && drops[0].velocity[2] == 0 && drops[0].normal[2] == 1);
	assert (Blood_Shape (&drops[0], &s, middle, stretch) && stretch[0] > 1 && stretch[0] < 2.2f);
	Run (&blood, &s, 1, &room);
	assert (Blood_Shape (&drops[0], &s, middle, stretch) && fabsf (stretch[0] - 2.2f) < 1e-4f && stretch[1] == stretch[0] && fabsf (stretch[2] - 1 / (2.2f * 2.2f)) < 1e-4f);
	assert (fabsf (middle[2] - stretch[2] * 0.5f) < 1e-4f && drops[0].position[0] == 10);

	/* Thrown at a wall it stays on the wall and runs down it, a drop twice
	 * the size four times as fast, long downward as it goes; at the foot
	 * of the wall it lies on the floor. */
	Blood_Init (&blood, drops, 8);
	const float at[3] = {90, 0, 100}, at_wall[3] = {300, 0, 30};
	Blood_Spawn (&blood, at, at_wall, 1);
	const float beside[3] = {90, 40, 100};
	Blood_Spawn (&blood, beside, at_wall, 2);
	Run (&blood, &s, 0.1f, &room);
	assert (drops[0].state == BLOOD_RUNNING && drops[1].state == BLOOD_RUNNING && fabsf (drops[0].position[0] - 99.65f) < 1e-3f && drops[0].normal[0] == -1);
	const float began[2] = {drops[0].position[2], drops[1].position[2]};
	Run (&blood, &s, 1, &room);
	const float ran[2] = {began[0] - drops[0].position[2], began[1] - drops[1].position[2]};
	printf ("on a wall a drop of radius 1 ran %.1f in a second, one of radius 2 %.1f\n", ran[0], ran[1]);
	assert (fabsf (ran[0] - 9) < 0.3f && fabsf (ran[1] - 36) < 1 && fabsf (drops[0].position[0] - 99.65f) < 1e-3f);
	assert (Blood_Shape (&drops[0], &s, middle, stretch) && stretch[2] > stretch[0] * 2);
	Run (&blood, &s, 4, &room);
	assert (drops[1].state == BLOOD_POOLED && drops[1].normal[2] == 1 && drops[1].position[2] < 1 && drops[0].state == BLOOD_RUNNING);
	/* Where the wall ends above the floor, it falls from the end of it. */
	Blood_Init (&blood, drops, 8);
	room.wall_from = 80;
	Blood_Spawn (&blood, at, at_wall, 2);
	Run (&blood, &s, 0.1f, &room);
	assert (drops[0].state == BLOOD_RUNNING);
	Run (&blood, &s, 1.2f, &room);
	assert (drops[0].state != BLOOD_RUNNING && drops[0].position[2] < 80);
	Run (&blood, &s, 2, &room);
	assert (drops[0].state == BLOOD_POOLED);
	room.wall_from = 0;

	/* Thrown up at a ceiling it hangs there, long downward, a second and a
	 * fifth for a drop of radius 1, and then falls to the floor. */
	Blood_Init (&blood, drops, 8);
	const float under[3] = {0, 0, 190}, up[3] = {0, 0, 300};
	Blood_Spawn (&blood, under, up, 1);
	Run (&blood, &s, 0.2f, &room);
	assert (drops[0].state == BLOOD_HANGING && fabsf (drops[0].position[2] - 199.65f) < 1e-3f && Blood_Shape (&drops[0], &s, middle, stretch) && stretch[2] > 1.3f);
	Run (&blood, &s, 0.9f, &room);
	assert (drops[0].state == BLOOD_HANGING);
	Run (&blood, &s, 0.3f, &room);
	assert (drops[0].state == BLOOD_FALLING);
	Run (&blood, &s, 2, &room);
	assert (drops[0].state == BLOOD_POOLED);

	/* Nothing draws drops together: two in the air near each other go on as
	 * they were going. Two that touch are one, as large as both, where the
	 * middle of them was, and going as the two of them were going. */
	{
		blood_settings_t weightless = s;
		weightless.gravity = 0;
		Blood_Init (&blood, drops, 8);
		const float left[3] = {-2, 0, 100}, right[3] = {2, 0, 100}, going[3] = {0, 30, 0}, slower[3] = {0, 24, 0};
		Blood_Spawn (&blood, left, going, 1);
		Blood_Spawn (&blood, right, slower, 1);
		for (int i = 0; i < 20; ++i)
			Blood_Step (&blood, &weightless, 1.0f / 72, NULL, NULL);
		assert (blood.live == 2 && drops[0].velocity[0] == 0 && drops[1].velocity[0] == 0 && drops[0].position[0] == -2 && drops[1].position[0] == 2);
		assert (drops[0].velocity[1] == 30 && drops[1].velocity[1] == 24);
		/* thrown at each other, they meet and are one */
		Blood_Init (&blood, drops, 8);
		const float toward[3] = {60, 30, 0}, back[3] = {-60, 24, 0};
		Blood_Spawn (&blood, left, toward, 1);
		Blood_Spawn (&blood, right, back, 1);
		int steps = 0;
		for (; steps < 200 && blood.live == 2; ++steps)
			Blood_Step (&blood, &weightless, 1.0f / 72, NULL, NULL);
		const blood_drop_t *one = drops[0].state != BLOOD_GONE ? &drops[0] : &drops[1];
		printf ("two drops thrown at each other were one after %d steps\n", steps);
		assert (blood.live == 1 && steps < 5 && fabsf (one->radius - cbrtf (2)) < 1e-4f && fabsf (one->position[0]) < 1e-3f && fabsf (one->velocity[1] - 27) < 1e-3f &&
				fabsf (one->velocity[0]) < 1e-3f);
		/* A drop grows no larger than the largest. */
		Blood_Init (&blood, drops, 8);
		Blood_Spawn (&blood, left, still, 4.5f);
		Blood_Spawn (&blood, right, still, 4.5f);
		Blood_Step (&blood, &weightless, 1.0f / 72, NULL, NULL);
		assert (blood.live == 1 && drops[0].radius == 5);
	}
	/* Beads. With no small drop to pool, one that lands on a floor stays
	 * round: a ball sat a little into the floor, no wider than it was.
	 * A drop that is not small pools whatever is set. Two beads that touch
	 * are one bead while that is still small, and a pool once it is not; a
	 * bead a pool's edge reaches is taken into the pool. */
	{
		blood_settings_t beads = s;
		beads.pools = 0;
		Blood_Init (&blood, drops, 8);
		const float here[3] = {0, 0, 20}, big[3] = {60, 0, 20};
		Blood_Spawn (&blood, here, still, 1);
		Blood_Spawn (&blood, big, still, 1.6f);
		Run (&blood, &beads, 2, &room);
		assert (drops[0].state == BLOOD_POOLED && drops[0].bead && !drops[0].awake && drops[1].state == BLOOD_POOLED && !drops[1].bead);
		assert (Blood_Shape (&drops[0], &beads, middle, stretch) && fabsf (stretch[0] - 1.08f) < 1e-4f && fabsf (stretch[2] - 0.8f) < 1e-4f);
		/* its underside a little under the floor, its top well over it */
		assert (middle[2] - stretch[2] < 0 && middle[2] - stretch[2] > -0.2f && middle[2] + stretch[2] > 1.3f);
		assert (Blood_Shape (&drops[1], &beads, middle, stretch) && stretch[0] > 3.4f && stretch[2] < 0.4f);
		/* a second bead beside the first: one bead, still small */
		const float touching[3] = {1.2f, 0, 20};
		Blood_Spawn (&blood, touching, still, 0.8f);
		Run (&blood, &beads, 1, &room);
		assert (blood.live == 2 && drops[0].bead && fabsf (drops[0].radius - cbrtf (1 + 0.512f)) < 1e-4f);
		/* and another, which makes it too large to be one: it spreads */
		const float again[3] = {0.5f, 0, 20};
		Blood_Spawn (&blood, again, still, 1.4f);
		Run (&blood, &beads, 0.3f, &room);
		assert (blood.live == 2 && !drops[0].bead && drops[0].radius > 1.5f && drops[0].held < 0.3f);
		Run (&blood, &beads, 1, &room);
		assert (Blood_Shape (&drops[0], &beads, middle, stretch) && stretch[0] > drops[0].radius * 2);
		/* a bead within a pool's edge is taken into the pool; one beyond it is not */
		Blood_Init (&blood, drops, 8);
		const float pool_at[3] = {0, 0, 5}, within[3] = {3.5f, 0, 5}, beyond[3] = {0, 6, 5};
		Blood_Spawn (&blood, pool_at, still, 2);
		Run (&blood, &beads, 1, &room);
		Blood_Spawn (&blood, within, still, 1);
		Blood_Spawn (&blood, beyond, still, 1);
		Run (&blood, &beads, 1, &room);
		assert (blood.live == 2 && fabsf (drops[0].radius - cbrtf (9)) < 1e-4f && !drops[0].bead && drops[2].bead && fabsf (drops[2].position[1] - 6) < 1e-4f);
		/* With every small drop to pool, none is a bead; as it is set, two in three pool. */
		enum { MANY = 600 };
		static blood_drop_t many[MANY];
		blood_t				floor;
		beads.pools = pooling;
		Blood_Init (&floor, many, MANY);
		for (int i = 0; i < MANY; ++i)
		{
			const float at[3] = {(float)(i % 30) * 40 - 600 + (float)(i % 7), (float)(i / 30) * 40 - 400 + (float)(i % 5), 5};
			Blood_Spawn (&floor, at, still, 0.5f + (float)(i % 9) * 0.1f);
		}
		Run (&floor, &beads, 1, &room);
		int pooled = 0;
		for (int i = 0; i < MANY; ++i)
			pooled += many[i].state == BLOOD_POOLED && !many[i].bead;
		printf ("of %d small drops that landed, %d spread into pools\n", MANY, pooled);
		assert (floor.live == MANY && pooled > 360 && pooled < 440);
	}
	/* A drop that falls on a pool is taken into it: the pool is where it
	 * was, larger, and as new as the drop. Two pools whose edges touch are
	 * one pool. */
	Blood_Init (&blood, drops, 8);
	Blood_Spawn (&blood, above, still, 1);
	Run (&blood, &s, 3, &room);
	assert (drops[0].state == BLOOD_POOLED && drops[0].age > 2.9f);
	const float over[3] = {10.5f, 20, 30};
	Blood_Spawn (&blood, over, still, 1);
	Run (&blood, &s, 0.5f, &room);
	assert (blood.live == 1 && drops[0].state == BLOOD_POOLED && fabsf (drops[0].radius - cbrtf (2)) < 1e-4f && drops[0].position[0] == 10 && drops[0].age < 0.6f);
	assert (fabsf (drops[0].position[2] - cbrtf (2) * 0.35f) < 1e-3f);
	const float next_to[3] = {13.5f, 20, 20};
	Blood_Spawn (&blood, next_to, still, 1);
	Run (&blood, &s, 0.2f, &room);
	assert (blood.live == 2); /* coming down past the pool it is too far off to be taken in */
	Run (&blood, &s, 0.5f, &room);
	assert (blood.live == 1 && drops[0].position[0] > 10 && drops[0].position[0] < 13.5f && fabsf (drops[0].radius - cbrtf (3)) < 1e-3f);
	/* A pool further off than their edges reach is left a pool of its own. */
	const float far_off[3] = {30, 20, 20};
	Blood_Spawn (&blood, far_off, still, 1);
	Run (&blood, &s, 1, &room);
	assert (blood.live == 2);

	/* A drop dries up: smaller over its last three seconds, and then gone. */
	Blood_Init (&blood, drops, 8);
	Blood_Spawn (&blood, above, still, 1);
	Run (&blood, &s, 16.9f, &room);
	assert (Blood_Shape (&drops[0], &s, middle, stretch) && fabsf (stretch[0] - 2.2f) < 1e-3f);
	Run (&blood, &s, 1.6f, &room);
	assert (Blood_Shape (&drops[0], &s, middle, stretch) && stretch[0] > 0.8f && stretch[0] < 1.3f);
	Run (&blood, &s, 1.6f, &room);
	assert (drops[0].state == BLOOD_GONE && blood.live == 0 && !Blood_Shape (&drops[0], &s, middle, stretch));

	/* A pool is flatter the more there is in it: its width goes up faster
	 * than its size, and what is in it is spread as thin as that leaves, so
	 * a large pool is a sheet and not a lens. Whatever its shape it holds
	 * what the drop held. With no flattening every pool has one shape. */
	{
		Blood_Init (&blood, drops, 8);
		float last = 1;
		for (int i = 0; i < 3; ++i)
		{
			const float r = (float)(1 << i), here[3] = {(float)i * 200 - 300, 0, 5};
			assert (Blood_Spawn (&blood, here, still, r) == i);
		}
		Run (&blood, &s, 1, &room);
		for (int i = 0; i < 3; ++i)
		{
			const float r = (float)(1 << i);
			assert (drops[i].state == BLOOD_POOLED && Blood_Shape (&drops[i], &s, middle, stretch));
			printf ("a pool of radius %g is %.2f across and %.3f thick\n", r, stretch[0] * 2, stretch[2] * 2);
			assert (fabsf (stretch[0] - 2.2f * powf (r, 1.25f)) < 1e-3f && fabsf (stretch[0] * stretch[0] * stretch[2] - r * r * r) < 1e-3f * r * r * r);
			assert (stretch[2] / stretch[0] < last * 0.75f);
			last = stretch[2] / stretch[0];
			/* lying on the floor: its underside half its thickness under it */
			assert (fabsf (middle[2] - stretch[2] * 0.5f) < 1e-3f);
		}
		blood_settings_t lens = s;
		lens.flatten = 1;
		assert (Blood_Shape (&drops[2], &lens, middle, stretch) && fabsf (stretch[0] - 8.8f) < 1e-3f && fabsf (stretch[2] - 4 / 4.84f) < 1e-3f);
	}
	/* Some pools go on spreading. One that does is as wide as any other
	 * when it has landed, and over the next eight seconds creeps out to as
	 * much as 1.7 times that, thinner as it goes and holding what it held;
	 * it is not left to lie still until it has done. One that does not is
	 * done in half a second. */
	{
		blood_settings_t all = s;
		all.creep = 1;
		Blood_Init (&blood, drops, 8);
		const float here[3] = {0, 0, 5};
		Blood_Spawn (&blood, here, still, 1);
		Run (&blood, &all, 0.7f, &room);
		assert (drops[0].state == BLOOD_POOLED && drops[0].creeps > 1.27f && drops[0].creeps <= 1.7f && drops[0].awake);
		assert (Blood_Shape (&drops[0], &all, middle, stretch) && stretch[0] > 2.2f && stretch[0] < 2.4f);
		float width = stretch[0];
		for (int i = 0; i < 16; ++i)
		{
			Run (&blood, &all, 0.5f, &room);
			assert (Blood_Shape (&drops[0], &all, middle, stretch) && stretch[0] >= width && fabsf (stretch[0] * stretch[0] * stretch[2] - 1) < 1e-3f);
			width = stretch[0];
		}
		printf ("a pool that creeps went from 4.4 across to %.2f in eight seconds\n", width * 2);
		assert (fabsf (width - 2.2f * drops[0].creeps) < 1e-3f && !drops[0].awake);
		Run (&blood, &all, 2, &room);
		assert (Blood_Shape (&drops[0], &all, middle, stretch) && stretch[0] == width);
		Blood_Init (&blood, drops, 8);
		Blood_Spawn (&blood, here, still, 1);
		Run (&blood, &s, 0.7f, &room);
		assert (drops[0].creeps == 0 && !drops[0].awake && Blood_Shape (&drops[0], &s, middle, stretch) && fabsf (stretch[0] - 2.2f) < 1e-4f);
		/* A bead beyond a pool's edge when the pool landed is taken in when the pool creeps out to it. */
		blood_settings_t far = all;
		far.pools = 0;
		Blood_Init (&blood, drops, 8);
		const float pool_at[3] = {0, 0, 5}, bead_at[3] = {8.5f, 0, 5};
		Blood_Spawn (&blood, pool_at, still, 2);
		Blood_Spawn (&blood, bead_at, still, 1);
		Run (&blood, &far, 1, &room);
		/* the pool is 5.2 to its edge and the bead 1: they touch at 4.7 apart, and are 8.5 */
		assert (blood.live == 2 && drops[1].bead && drops[0].creeps > 1.27f);
		Run (&blood, &far, 9, &room);
		if (drops[0].creeps * 5.233f + 1 > 8.5f / 0.75f) assert (blood.live == 1 && fabsf (drops[0].radius - cbrtf (9)) < 1e-4f);
		else
			assert (blood.live == 2);
		/* As it is set, half the pools creep. */
		enum { MANY = 600 };
		static blood_drop_t many[MANY];
		blood_t				floor;
		all.creep = creeping;
		Blood_Init (&floor, many, MANY);
		for (int i = 0; i < MANY; ++i)
		{
			const float at[3] = {(float)(i % 30) * 60 - 900 + (float)(i % 7), (float)(i / 30) * 60 - 600 + (float)(i % 5), 5};
			Blood_Spawn (&floor, at, still, 0.6f + (float)(i % 9) * 0.1f);
		}
		Run (&floor, &all, 1, &room);
		int creep = 0;
		for (int i = 0; i < MANY; ++i)
			creep += many[i].creeps > 1;
		printf ("of %d pools, %d go on spreading\n", MANY, creep);
		assert (floor.live == MANY && creep > 260 && creep < 340);
	}
	/* A drop with no time to dry in never dries. */
	{
		blood_settings_t lasting = s;
		lasting.lifetime = 0;
		Blood_Init (&blood, drops, 8);
		Blood_Spawn (&blood, above, still, 1);
		for (int i = 0; i < 400; ++i)
			Blood_Step (&blood, &lasting, 0.1f, Room, &room);
		assert (blood.live == 1 && drops[0].state == BLOOD_POOLED && drops[0].age > 39 && Blood_Shape (&drops[0], &lasting, middle, stretch) && fabsf (stretch[0] - 2.2f) < 1e-3f);
	}
	/* Two thousand pools on a floor, too far apart to have to do with each
	 * other: once they have landed they lie still and are looked at no
	 * more, and a step over all of them is nothing. A drop that falls on
	 * one is taken into it all the same, and a pool that lands by one
	 * joins it. */
	{
		enum { MANY = 2000 };
		static blood_drop_t many[MANY + 8];
		blood_t				floor;
		Blood_Init (&floor, many, MANY + 8);
		for (int i = 0; i < MANY; ++i)
		{
			const float here[3] = {(float)(i % 50) * 40 - 1000, (float)(i / 50) * 40 - 800, 3};
			assert (Blood_Spawn (&floor, here, still, 1) == i);
		}
		Run (&floor, &s, 1, &room);
		int asleep = 0;
		for (int i = 0; i < MANY; ++i)
			asleep += many[i].state == BLOOD_POOLED && !many[i].awake;
		assert (floor.live == MANY && asleep == MANY);
		int met = 0;
		for (int i = 0; i < 100; ++i)
			Blood_Step (&floor, &s, 1.0f / 72, Room, &room);
		for (int i = 0; i < MANY; ++i)
			met += many[i].awake;
		assert (met == 0 && floor.live == MANY);
		const float onto[3] = {many[777].position[0] + 0.5f, many[777].position[1], 40}, beside[3] = {many[1234].position[0] + 3.0f, many[1234].position[1], 40};
		Blood_Spawn (&floor, onto, still, 1);
		Blood_Spawn (&floor, beside, still, 1);
		Run (&floor, &s, 1, &room);
		assert (floor.live == MANY && fabsf (many[777].radius - cbrtf (2)) < 1e-4f && fabsf (many[1234].radius - cbrtf (2)) < 1e-4f && many[778].radius == 1);
	}
	/* With no place free a new drop takes the oldest one's, and is known
	 * for a new drop by its number. */
	Blood_Init (&blood, drops, 3);
	for (int i = 0; i < 3; ++i)
	{
		const float here[3] = {(float)i * 50, 0, 100};
		assert (Blood_Spawn (&blood, here, still, 1) == i);
		Blood_Step (&blood, &s, 0.01f, Room, &room);
	}
	const float more[3] = {500, 0, 100};
	assert (blood.live == 3 && Blood_Spawn (&blood, more, still, 1) == 0 && blood.live == 3 && drops[0].position[0] == 500 && drops[0].born == 2 && drops[0].age == 0);
	/* What cannot be: no blood, no room for any, a drop of no size or at no place. */
	const float nowhere[3] = {NAN, 0, 0};
	assert (Blood_Spawn (NULL, above, still, 1) == -1 && Blood_Spawn (&blood, above, still, 0) == -1 && Blood_Spawn (&blood, nowhere, still, 1) == -1);
	assert (Blood_Spawn (&blood, above, NULL, 1) >= 0);
	blood_t none;
	Blood_Init (&none, NULL, 5);
	assert (none.capacity == 0 && Blood_Spawn (&none, above, still, 1) == -1);
	Blood_Step (NULL, &s, 0.1f, Room, &room);
	Blood_Step (&blood, NULL, 0.1f, Room, &room);
	Blood_Step (&blood, &s, NAN, Room, &room);
	Blood_Step (&none, &s, 0.1f, Room, &room);
	assert (!Blood_Shape (NULL, &s, middle, stretch) && !Blood_Shape (&drops[0], NULL, middle, stretch));
	puts ("PASS: blood as drops");
	return 0;
}
