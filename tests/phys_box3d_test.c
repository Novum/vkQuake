/* Rigid bodies by Box3D, in Quake's units: angles both ways, as the renderer
 * turns a brush model; the corners of a box world's pieces; a crate made of
 * pieces dropped on a floor made of pieces, resting where it should; boxes
 * and points moved against the crate, upright and turned; a mover pushing
 * it; and a piece as large as a map made in parts. */
#include "phys_box3d.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SOLID (1u << 2)
#define DEG	  (3.14159265358979f / 180.0f)

static int failures;
#define CHECK(cond, ...)                                    \
	do                                                      \
	{                                                       \
		if (!(cond))                                        \
		{                                                   \
			++failures;                                     \
			printf ("FAIL %s:%d: ", __FILE__, __LINE__);    \
			printf (__VA_ARGS__);                           \
			printf ("\n");                                  \
		}                                                   \
	} while (0)

/* A convex solid of planes facing out of it: a cut for each, in front of
 * which is nothing. */
static boxw_t *Solid (const boxw_plane_t *planes, int count)
{
	boxw_node_t nodes[32];
	for (int i = 0; i < count; ++i)
		nodes[i] = (boxw_node_t){i, {-1, i + 1 < count ? i + 1 : -2}};
	return BoxWorld_Build (nodes, count, planes, count, 0, SOLID, 4096);
}

static boxw_t *Cube (float half)
{
	const boxw_plane_t sides[6] = {{{1, 0, 0}, half}, {{-1, 0, 0}, half}, {{0, 1, 0}, half}, {{0, -1, 0}, half}, {{0, 0, 1}, half}, {{0, 0, -1}, half}};
	return Solid (sides, 6);
}

/* Quake's renderer turns a brush model by Rz(yaw) Ry(pitch) Rx(roll), with
 * its pitch as the entity has it (r_brush.c negates it, and
 * R_RotateForEntity negates it again). */
static void QuakeTurn (const float angles[3], const float v[3], float out[3])
{
	const float cy = cosf (angles[1] * DEG), sy = sinf (angles[1] * DEG), cp = cosf (angles[0] * DEG), sp = sinf (angles[0] * DEG), cr = cosf (angles[2] * DEG),
				sr = sinf (angles[2] * DEG);
	const float x1 = v[0], y1 = v[1] * cr - v[2] * sr, z1 = v[1] * sr + v[2] * cr;	/* Rx */
	const float x2 = x1 * cp + z1 * sp, y2 = y1, z2 = -x1 * sp + z1 * cp;			/* Ry */
	out[0] = x2 * cy - y2 * sy;
	out[1] = x2 * sy + y2 * cy;
	out[2] = z2;
}

static void QuatTurn (const float q[4], const float v[3], float out[3])
{
	/* v + 2 w (q x v) + 2 q x (q x v) */
	const float t[3] = {2 * (q[1] * v[2] - q[2] * v[1]), 2 * (q[2] * v[0] - q[0] * v[2]), 2 * (q[0] * v[1] - q[1] * v[0])};
	out[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
	out[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
	out[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
}

static void TestAngles (void)
{
	srand (3);
	float worst_turn = 0, worst_back = 0;
	for (int i = 0; i < 2000; ++i)
	{
		float angles[3] = {(float)(rand () % 17800) / 100.0f - 89, (float)(rand () % 36000) / 100.0f - 180, (float)(rand () % 36000) / 100.0f - 180};
		if (i == 0) angles[0] = angles[1] = angles[2] = 0;
		float q[4], back[3];
		PhysB3_AnglesToQuat (angles, q);
		const float v[3] = {13, -7, 29};
		float		a[3], b[3];
		QuakeTurn (angles, v, a);
		QuatTurn (q, v, b);
		for (int k = 0; k < 3; ++k)
			worst_turn = fmaxf (worst_turn, fabsf (a[k] - b[k]));
		PhysB3_QuatToAngles (q, back);
		/* The angles back turn the same way. */
		QuakeTurn (back, v, b);
		for (int k = 0; k < 3; ++k)
			worst_back = fmaxf (worst_back, fabsf (a[k] - b[k]));
	}
	CHECK (worst_turn < 1e-3f, "a quaternion turns a point %g off where the renderer turns it", worst_turn);
	CHECK (worst_back < 1e-2f, "angles taken back from a quaternion turn a point %g off", worst_back);
	/* Straight up: one angle less, but the same turn. */
	const float up[3] = {-90, 30, 20};
	float		q[4], back[3], a[3], b[3];
	const float v[3] = {13, -7, 29};
	PhysB3_AnglesToQuat (up, q);
	PhysB3_QuatToAngles (q, back);
	QuakeTurn (up, v, a);
	QuakeTurn (back, v, b);
	CHECK (fabsf (a[0] - b[0]) + fabsf (a[1] - b[1]) + fabsf (a[2] - b[2]) < 1e-2f, "pitched straight up, the angles back turn another way");
}

static void TestCorners (void)
{
	boxw_t *cube = Cube (16);
	assert (cube);
	float		corners[64][3];
	const float big_min[3] = {-100, -100, -100}, big_max[3] = {100, 100, 100};
	int			count = BoxWorld_PieceCorners (cube, 0, big_min, big_max, corners, 64);
	CHECK (count == 8, "a cube has %d corners", count);
	for (int i = 0; i < count; ++i)
		for (int k = 0; k < 3; ++k)
			CHECK (fabsf (fabsf (corners[i][k]) - 16) < 0.01f, "a cube's corner is at %g", corners[i][k]);
	/* Cut by a box that holds half of it. */
	const float half_min[3] = {0, -100, -100};
	count = BoxWorld_PieceCorners (cube, 0, half_min, big_max, corners, 64);
	CHECK (count == 8, "half a cube has %d corners", count);
	for (int i = 0; i < count; ++i)
		CHECK (corners[i][0] > -0.01f, "half a cube has a corner at x %g", corners[i][0]);
	const float away_min[3] = {50, 50, 50};
	CHECK (BoxWorld_PieceCorners (cube, 0, away_min, big_max, corners, 64) == 0, "a box away from the cube has some of it");
	BoxWorld_Free (cube);
}

static void TestCrate (void)
{
	/* A floor at z 0, under all of the box from -512 to 512. */
	const boxw_plane_t floor_plane[1] = {{{0, 0, 1}, 0}};
	boxw_t			  *floor = Solid (floor_plane, 1);
	boxw_t			  *crate = Cube (16);
	assert (floor && crate);
	physb3_t *world = PhysB3_Create (800);
	assert (world);
	const float		zero[3] = {0, 0, 0};
	const float		floor_min[3] = {-512, -512, -64}, floor_max[3] = {512, 512, 64};
	int				shapes = 0;
	physb3_body_t	ground = PhysB3_AddModel (world, PHYSB3_STILL, floor, floor_min, floor_max, zero, zero, 0, &shapes);
	CHECK (ground >= 0 && shapes == 1, "the floor is %d shapes", shapes);
	const float		crate_min[3] = {-64, -64, -64}, crate_max[3] = {64, 64, 64}, high[3] = {0, 0, 100};
	physb3_body_t	box = PhysB3_AddModel (world, PHYSB3_LOOSE, crate, crate_min, crate_max, high, zero, 150, &shapes);
	CHECK (box >= 0 && shapes == 1, "the crate is %d shapes", shapes);
	/* 1 m a side at 150 kg a cubic metre. */
	CHECK (fabsf (PhysB3_Mass (world, box) - 150) < 1, "the crate weighs %g kg", PhysB3_Mass (world, box));
	for (int tick = 0; tick < 72 * 3; ++tick)
		PhysB3_Step (world, 1.0f / 72);
	float origin[3], angles[3], velocity[3];
	PhysB3_Place (world, box, origin, angles, velocity);
	CHECK (fabsf (origin[2] - 16) < 0.5f && fabsf (origin[0]) < 0.5f && fabsf (origin[1]) < 0.5f, "the crate rests at %g %g %g, not 0 0 16", origin[0], origin[1], origin[2]);
	CHECK (fabsf (angles[0]) + fabsf (angles[1]) + fabsf (angles[2]) < 1, "the crate lies turned by %g %g %g", angles[0], angles[1], angles[2]);
	CHECK (!PhysB3_Awake (world, box), "the crate is still awake after three seconds");
	float mins[3], maxs[3];
	PhysB3_Bounds (world, box, mins, maxs);
	/* Box3D gives a body's box a margin, under a unit. */
	CHECK (mins[2] < 0 && mins[2] > -1 && maxs[2] > 32 && maxs[2] < 33, "the crate is between z %g and %g", mins[2], maxs[2]);

	/* A player's box dropped on it stops a little over its top. */
	const float pmin[3] = {-8, -8, -24}, pmax[3] = {8, 8, 32};
	const float above[3] = {0, 0, 200}, below[3] = {0, 0, 0};
	boxw_trace_t t;
	PhysB3_Sweep (world, box, above, below, pmin, pmax, &t);
	const float feet = 200 - 200 * t.fraction - 24;
	CHECK (t.fraction < 1 && feet > 32 && feet < 32.5f, "a box dropped on the crate stops with its feet at %g", feet);
	CHECK (t.normal[2] > 0.99f, "the crate's top faces %g %g %g", t.normal[0], t.normal[1], t.normal[2]);
	CHECK (!t.startsolid, "a box from above began in the crate");
	/* From there it can go along the top and up, but not down. */
	const float rest[3] = {0, 0, 200 - 200 * t.fraction}, along[3] = {40, 0, rest[2]}, up[3] = {0, 0, rest[2] + 20}, down[3] = {0, 0, rest[2] - 20};
	PhysB3_Sweep (world, box, rest, along, pmin, pmax, &t);
	CHECK (t.fraction == 1, "a box on the crate is stopped going along it, at %g", t.fraction);
	PhysB3_Sweep (world, box, rest, up, pmin, pmax, &t);
	CHECK (t.fraction == 1, "a box on the crate is stopped going up, at %g", t.fraction);
	PhysB3_Sweep (world, box, rest, down, pmin, pmax, &t);
	CHECK (t.fraction < 0.05f, "a box on the crate goes %g of the way down into it", t.fraction);
	/* A point: a shot. */
	const float point[3] = {0, 0, 0}, gun[3] = {-100, 5, 20}, aim[3] = {100, 5, 20};
	PhysB3_Sweep (world, box, gun, aim, point, point, &t);
	const float struck = -100 + 200 * t.fraction;
	CHECK (t.fraction < 1 && struck > -16.1f && struck < -15.9f, "a shot meets the crate's side at x %g", struck);
	CHECK (t.normal[0] < -0.99f, "the crate's side faces %g %g %g", t.normal[0], t.normal[1], t.normal[2]);
	/* A box that begins in it is let out. */
	const float inside[3] = {0, 0, 16}, out[3] = {100, 0, 16};
	PhysB3_Sweep (world, box, inside, out, pmin, pmax, &t);
	CHECK (t.fraction == 1, "a box in the crate is kept in it, at %g", t.fraction);
	CHECK (PhysB3_Overlaps (world, box, inside, pmin, pmax), "a box in the crate is not in it");
	CHECK (!PhysB3_Overlaps (world, box, above, pmin, pmax), "a box above the crate is in it");

	/* Turned a quarter of a right angle about z, the crate's corner reaches
	 * 16 root 2 along x. */
	const float turned[3] = {0, 45, 0}, on_floor[3] = {0, 0, 16};
	PhysB3_Put (world, box, on_floor, turned, NULL);
	const float left[3] = {-100, 0, 30}, middle[3] = {0, 0, 30};
	PhysB3_Sweep (world, box, left, middle, pmin, pmax, &t);
	const float reach = -100 + 100 * t.fraction + pmax[0];
	CHECK (t.fraction < 1 && reach > -16 * 1.41421356f - 0.5f && reach < -16 * 1.41421356f, "a box meets the turned crate's corner at x %g", reach);

	/* A mover going into the crate pushes it. */
	PhysB3_Put (world, box, on_floor, zero, NULL);
	const float mover_min[3] = {-16, -16, 0}, mover_max[3] = {16, 16, 56}, start[3] = {-40, 0, 1};
	physb3_body_t pusher = PhysB3_AddBox (world, mover_min, mover_max, start, true);
	CHECK (pusher >= 0, "no mover");
	float at[3] = {start[0], start[1], start[2]};
	for (int tick = 0; tick < 72; ++tick)
	{
		at[0] += 100.0f / 72;
		PhysB3_MoveTo (world, pusher, at, zero, 1.0f / 72);
		PhysB3_Step (world, 1.0f / 72);
	}
	PhysB3_Place (world, box, origin, angles, velocity);
	CHECK (origin[0] > 40, "a mover gone 100 units past the crate's side pushed it only to x %g", origin[0]);
	PhysB3_Place (world, pusher, origin, NULL, NULL);
	CHECK (fabsf (origin[0] - at[0]) < 0.5f, "the mover is at x %g, not %g", origin[0], at[0]);

	int awake = 0;
	CHECK (PhysB3_Bodies (world, &awake) == 3, "there are %d bodies", PhysB3_Bodies (world, NULL));
	PhysB3_Remove (world, pusher);
	CHECK (!PhysB3_Exists (world, pusher) && PhysB3_Bodies (world, NULL) == 2, "a mover taken away is still there");

	/* A player's box, which pushes only up and down, walked up to the crate
	 * as the server's own collision lets it, a sixth of a unit off, leaves it
	 * where it is: pushing it is left to the server. */
	PhysB3_Put (world, box, on_floor, zero, NULL);
	physb3_body_t walker = PhysB3_AddBox (world, mover_min, mover_max, start, false);
	at[0] = start[0];
	for (int tick = 0; tick < 72; ++tick)
	{
		at[0] = fminf (at[0] + 100.0f / 72, -32.16f);
		PhysB3_MoveTo (world, walker, at, zero, 1.0f / 72);
		PhysB3_Step (world, 1.0f / 72);
	}
	PhysB3_Place (world, box, origin, angles, velocity);
	CHECK (fabsf (origin[0]) < 1, "a player's box walked into the crate pushed it to x %g", origin[0]);
	/* But a crate dropped on it lands on it. */
	const float over[3] = {at[0], 0, 100};
	PhysB3_Put (world, box, over, zero, NULL);
	for (int tick = 0; tick < 72; ++tick)
	{
		PhysB3_MoveTo (world, walker, at, zero, 1.0f / 72);
		PhysB3_Step (world, 1.0f / 72);
	}
	PhysB3_Place (world, box, origin, angles, velocity);
	CHECK (fabsf (origin[2] - (1 + 56 + 16)) < 1, "a crate dropped on a player's box is at z %g, not on its top at %g", origin[2], 1.0f + 56 + 16);
	PhysB3_Remove (world, walker);

	/* A crate slid into a player who is standing still stops against them.
	 * With nothing to slow it, it must not go through. */
	PhysB3_Put (world, box, on_floor, zero, NULL);
	const float stand[3] = {64, 0, 1};
	physb3_body_t still = PhysB3_AddBox (world, mover_min, mover_max, stand, false);
	CHECK (still >= 0, "no still player");
	const float slide[3] = {400, 0, 0};
	PhysB3_Put (world, box, on_floor, zero, slide);
	for (int tick = 0; tick < 72; ++tick)
	{
		PhysB3_MoveTo (world, still, stand, zero, 1.0f / 72);
		PhysB3_Step (world, 1.0f / 72);
	}
	PhysB3_Place (world, box, origin, angles, velocity);
	CHECK (origin[0] > 20 && origin[0] < 40, "a crate slid into a still player is at x %g, not against them", origin[0]);
	PhysB3_Remove (world, still);

	/* The floor as large as the map, in parts. */
	const float map_min[3] = {-4096, -4096, -4096}, map_max[3] = {4096, 4096, 64};
	physb3_body_t whole = PhysB3_AddModel (world, PHYSB3_STILL, floor, map_min, map_max, zero, zero, 0, &shapes);
	CHECK (whole >= 0 && shapes == 8 * 8 * 4, "the whole floor is %d shapes", shapes);
	PhysB3_Free (world);
	BoxWorld_Free (floor);
	BoxWorld_Free (crate);
}

int main (void)
{
	TestAngles ();
	TestCorners ();
	TestCrate ();
	if (failures)
	{
		printf ("%d failed\n", failures);
		return 1;
	}
	printf ("ok\n");
	return 0;
}
