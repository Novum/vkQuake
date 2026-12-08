/* Holes in what Box3D moves things against: a slab says it holds a shape
 * only where the shape is over a strand along it, as a fence with holes in
 * its texture does (world_cutout.c). A cube and a capsule dropped over the
 * strand rest on the slab; dropped over a hole, they fall through it to the
 * floor. The slab is put off the origin and turned, and the strand moves
 * with it: what it is asked about is in its own frame. */
#include "phys_box3d_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define SOLID (1u << 2)

static int failures;
#define CHECK(cond, ...)                                 \
	do                                                   \
	{                                                    \
		if (!(cond))                                     \
		{                                                \
			++failures;                                  \
			printf ("FAIL %s:%d: ", __FILE__, __LINE__); \
			printf (__VA_ARGS__);                        \
			printf ("\n");                               \
		}                                                \
	} while (0)

/* A convex solid of planes facing out of it. */
static boxw_t *Solid (const boxw_plane_t *planes, int count)
{
	boxw_node_t nodes[32];
	for (int i = 0; i < count; ++i)
		nodes[i] = (boxw_node_t){i, {-1, i + 1 < count ? i + 1 : -2}};
	return BoxWorld_Build (nodes, count, planes, count, 0, SOLID, 4096);
}

static boxw_t *Block (float x, float y, float z_low, float z_high)
{
	const boxw_plane_t sides[6] = {{{1, 0, 0}, x}, {{-1, 0, 0}, x}, {{0, 1, 0}, y}, {{0, -1, 0}, y}, {{0, 0, 1}, z_high}, {{0, 0, -1}, -z_low}};
	return Solid (sides, 6);
}

/* The slab's say: it holds what is over its strand, from x -8 to 8 in its
 * own frame, and nothing elsewhere. What it was asked about is kept. */
typedef struct
{
	int	  asked;
	float low_z, high_z; /* of the boxes asked about */
} say_t;

static bool Strand (void *user, uint32_t piece, const float mins[3], const float maxs[3])
{
	say_t *say = user;
	(void)piece;
	/* One thread at a time here: the test steps one world on one thread. */
	++say->asked;
	say->low_z = fminf (say->low_z, mins[2]);
	say->high_z = fmaxf (say->high_z, maxs[2]);
	return mins[0] < 8 && maxs[0] > -8;
}

/* A capsule lying along y, `half` units long to each side of its middle. */
static b3BodyId Capsule (physb3_t *world, const float at[3], float half, float radius)
{
	b3BodyDef body = b3DefaultBodyDef ();
	body.type = b3_dynamicBody;
	body.position = (b3Vec3){at[0] / PHYSB3_UNITS_PER_METRE, at[1] / PHYSB3_UNITS_PER_METRE, at[2] / PHYSB3_UNITS_PER_METRE};
	const b3BodyId id = b3CreateBody (PhysB3_WorldId (world), &body);
	b3ShapeDef	   def = b3DefaultShapeDef ();
	def.density = 1000;
	const b3Capsule capsule = {{0, -half / PHYSB3_UNITS_PER_METRE, 0}, {0, half / PHYSB3_UNITS_PER_METRE, 0}, radius / PHYSB3_UNITS_PER_METRE};
	b3CreateCapsuleShape (id, &def, &capsule);
	return id;
}

/* A slab 256 by 256 and 4 thick about its origin, at `origin` turned by
 * `yaw`, over a floor at 0; things dropped over its strand and beside it.
 * `across` is the way across the strand in the world. */
static void Drop (float yaw, const float across[2])
{
	physb3_t *world = PhysB3_Create (800);
	const float floor_low[3] = {-1024, -1024, -16}, floor_high[3] = {1024, 1024, 0};
	PhysB3_AddStill (world, floor_low, floor_high);
	boxw_t		  *slab = Block (128, 128, 0, 4);
	const uint32_t pieces = BoxWorld_Pieces (slab);
	uint8_t		  *asked = calloc (pieces, 1);
	for (uint32_t p = 0; p < pieces; ++p)
		asked[p] = 1;
	say_t				 say = {0, 1e30f, -1e30f};
	const physb3_holes_t holes = {asked, pieces, Strand, &say};
	const float			 origin[3] = {100, 50, 60}, angles[3] = {0, yaw, 0};
	const float			 near_low[3] = {-200, -200, -50}, near_high[3] = {200, 200, 50};
	int					 shapes = 0;
	const physb3_body_t	 body = PhysB3_AddModelWithHoles (world, PHYSB3_STILL, slab, &holes, near_low, near_high, origin, angles, 0, &shapes);
	CHECK (body >= 0 && shapes > 0, "the slab was made (%d shapes)", shapes);

	/* Cubes 8 wide: one over the strand, one 40 off it, over a hole. */
	boxw_t		 *cube = Block (4, 4, -4, 4);
	const float	  cube_low[3] = {-8, -8, -8}, cube_high[3] = {8, 8, 8}, none[3] = {0, 0, 0};
	const float	  on[3] = {origin[0], origin[1], 90};
	const float	  off[3] = {origin[0] + across[0] * 40, origin[1] + across[1] * 40, 90};
	physb3_body_t held = PhysB3_AddModel (world, PHYSB3_LOOSE, cube, cube_low, cube_high, on, none, 500, NULL);
	physb3_body_t fell = PhysB3_AddModel (world, PHYSB3_LOOSE, cube, cube_low, cube_high, off, none, 500, NULL);
	/* Capsules 2 thick, lying along the strand's way and across it. */
	const float on_far[3] = {origin[0] + across[1] * 60, origin[1] - across[0] * 60, 90};
	const float off_far[3] = {origin[0] + across[0] * 40 + across[1] * 60, origin[1] + across[1] * 40 - across[0] * 60, 90};
	const b3BodyId rod_held = Capsule (world, on_far, 3, 2), rod_fell = Capsule (world, off_far, 3, 2);
	for (int i = 0; i < 240; ++i)
		PhysB3_Step (world, 1.0f / 60.0f);

	float at[3];
	PhysB3_Place (world, held, at, NULL, NULL);
	CHECK (fabsf (at[2] - 68) < 1.0f, "yaw %g: the cube over the strand rests on the slab, at 68: it is at %g %g %g", yaw, at[0], at[1], at[2]);
	PhysB3_Place (world, fell, at, NULL, NULL);
	CHECK (fabsf (at[2] - 4) < 1.0f, "yaw %g: the cube over a hole falls through to the floor, at 4: it is at %g %g %g", yaw, at[0], at[1], at[2]);
	const b3Vec3 rod_on = b3Body_GetPosition (rod_held), rod_off = b3Body_GetPosition (rod_fell);
	CHECK (fabsf (rod_on.z * PHYSB3_UNITS_PER_METRE - 66) < 1.0f, "yaw %g: the capsule over the strand rests on the slab, at 66: it is at %g", yaw,
		rod_on.z * PHYSB3_UNITS_PER_METRE);
	CHECK (fabsf (rod_off.z * PHYSB3_UNITS_PER_METRE - 2) < 1.0f, "yaw %g: the capsule over a hole falls to the floor, at 2: it is at %g", yaw,
		rod_off.z * PHYSB3_UNITS_PER_METRE);
	/* Asked in the slab's frame: the things over it are a little above its top, 4. */
	CHECK (say.asked > 0, "yaw %g: the slab was asked", yaw);
	CHECK (say.low_z > -20 && say.low_z < 10, "yaw %g: asked in its own frame: the lowest box asked about was at %g", yaw, say.low_z);
	float held_at[3], fell_at[3];
	PhysB3_Place (world, held, held_at, NULL, NULL);
	PhysB3_Place (world, fell, fell_at, NULL, NULL);
	printf ("yaw %g: asked %d times; resting at %.2f and %.2f, fallen to %.2f and %.2f\n", yaw, say.asked, held_at[2], rod_on.z * PHYSB3_UNITS_PER_METRE,
		fell_at[2], rod_off.z * PHYSB3_UNITS_PER_METRE);

	PhysB3_Free (world);
	BoxWorld_Free (cube);
	BoxWorld_Free (slab);
	free (asked);
}

/* A body with no holes is made as before: the slab without them holds both. */
static void NoHoles (void)
{
	physb3_t   *world = PhysB3_Create (800);
	boxw_t	   *slab = Block (128, 128, 0, 4), *cube = Block (4, 4, -4, 4);
	const float origin[3] = {0, 0, 60}, none[3] = {0, 0, 0};
	const float near_low[3] = {-200, -200, -50}, near_high[3] = {200, 200, 50}, cube_low[3] = {-8, -8, -8}, cube_high[3] = {8, 8, 8};
	CHECK (PhysB3_AddModelWithHoles (world, PHYSB3_STILL, slab, NULL, near_low, near_high, origin, none, 0, NULL) >= 0, "a slab with no holes was made");
	const float			at[3] = {40, 0, 90};
	const physb3_body_t c = PhysB3_AddModel (world, PHYSB3_LOOSE, cube, cube_low, cube_high, at, none, 500, NULL);
	for (int i = 0; i < 240; ++i)
		PhysB3_Step (world, 1.0f / 60.0f);
	float place[3];
	PhysB3_Place (world, c, place, NULL, NULL);
	CHECK (fabsf (place[2] - 68) < 1.0f, "a cube on a slab with no holes rests on it, at 68: it is at %g", place[2]);
	PhysB3_Free (world);
	BoxWorld_Free (cube);
	BoxWorld_Free (slab);
}

int main (void)
{
	const float along_x[2] = {1, 0}, along_y[2] = {0, 1};
	/* Unturned, the strand runs along y and across it is x; turned a
	 * quarter, it runs along x, and across it is y. */
	Drop (0, along_x);
	Drop (90, along_y);
	NoHoles ();
	if (failures)
	{
		printf ("%d failed\n", failures);
		return 1;
	}
	printf ("PASS: Box3D bodies rest on a slab's strand and fall through its holes, unturned and turned; a slab with no holes holds them\n");
	return 0;
}
