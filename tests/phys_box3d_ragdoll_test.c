/* A ragdoll of rigid bodies by Box3D, from a rig: its parts, joints and
 * weight; the pose it is begun in read back as it was; a body that falls
 * where it stands and one that is thrown, each coming to rest lying on the
 * floor with its joints together and within their limits, and the gun it
 * held still in its hand; a body that falls through the box of the monster
 * it was; one that lies on a lift and goes down with it; and a body taken
 * out of the world. */
#include "phys_box3d_internal.h"
#include "phys_box3d_ragdoll.h"
#include "phys_ragdoll.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ragdoll_man.h"

#define SOLID (1u << 2)
#define TICK  (1.0f / 72)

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

static ragdoll_rig_t rig;
static uint8_t		 joint_kinds[JOINTS];
static float		 radius;

/* The man's rig, his joints as the server would call them: his collarbones
 * are stiff, as SV_Ragdoll_JointKinds makes a shoulder with an arm below it. */
static void Rig (void)
{
	const ragdoll_skeleton_t man = Man ();
	memcpy (joint_kinds, kinds, sizeof (joint_kinds));
	joint_kinds[SHOULDER_L] = joint_kinds[SHOULDER_R] = RAGDOLL_JOINT_STIFF;
	const ragdoll_skeleton_t described = {man.joint_count, man.parents, man.bind, man.skinned, joint_kinds};
	const bool				 built = Ragdoll_BuildRig (&rig, &described);
	assert (built);
	radius = fminf (fmaxf (rig.reach * 0.09f, 2), 6);
}

/* The man standing in the bind pose, his feet on the ground at `at`. */
static void Standing (const float at[3], float pose[JOINTS][12])
{
	for (int j = 0; j < JOINTS; ++j)
	{
		memcpy (pose[j], bind[j], sizeof (pose[j]));
		pose[j][3] += at[0];
		pose[j][7] += at[1];
		pose[j][11] += at[2] - places[FOOT_L][2] + radius + 0.25f;
	}
}

/* A world with a floor at z 0, as wide as it need be. */
static physb3_t *Floored (void)
{
	physb3_t *world = PhysB3_Create (800);
	assert (world);
	const float mins[3] = {-2048, -2048, -64}, maxs[3] = {2048, 2048, 0};
	PhysB3_AddStill (world, mins, maxs);
	return world;
}

/* Steps until all of it is asleep, or `most` steps; how many it took. */
static int Rest (physb3_t *world, physb3_ragdoll_t *body, int most)
{
	int steps = 0;
	for (; steps < most && PhysB3_RagdollAwake (world, body); ++steps)
	{
		PhysB3_RagdollSettle (world, body);
		PhysB3_Step (world, TICK);
	}
	return steps;
}

static float Apart (const float a[12], const float b[12])
{
	const float d[3] = {a[3] - b[3], a[7] - b[7], a[11] - b[11]};
	return sqrtf (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
}

/* What every body at rest on the floor is: on it, not in it, lying and not
 * standing, its joints together and within their limits. */
static void Lying (physb3_t *world, physb3_ragdoll_t *body, const char *what)
{
	float root[3], mins[3], maxs[3];
	PhysB3_RagdollBounds (world, body, root, mins, maxs);
	CHECK (mins[2] > -0.35f && mins[2] < 0.35f, "%s: its lowest part is at %g, not on the floor at 0", what, mins[2]);
	CHECK (maxs[2] < 20, "%s: its highest part is at %g: it is not lying", what, maxs[2]);
	physb3_ragdoll_stats_t stats;
	PhysB3_RagdollStats (world, body, &stats);
	CHECK (stats.worst_gap < 0.5f, "%s: a joint is %g units apart", what, stats.worst_gap);
	CHECK (stats.worst_limit < 8, "%s: joint %d is %g degrees past its limit", what, stats.worst_joint, stats.worst_limit);
}

static void TestMade (void)
{
	physb3_t *world = Floored ();
	float	  pose[JOINTS][12];
	const float at[3] = {0, 0, 0}, still[3] = {0, 0, 0};
	Standing (at, pose);
	const float		  weight = PhysB3_RagdollWeight (rig.reach);
	physb3_ragdoll_t *body = PhysB3_AddRagdoll (world, &rig, joint_kinds, (const float (*)[12])pose, still, radius, weight);
	CHECK (body != NULL, "no body was made of the man");
	if (!body)
	{
		PhysB3_Free (world);
		return;
	}
	CHECK (fabsf (PhysB3_RagdollWeight (27) - 70) < 0.01f && fabsf (PhysB3_RagdollWeight (54) - 560) < 0.1f, "a man reaching 27 units weighs %g kg, one reaching 54 %g",
		PhysB3_RagdollWeight (27), PhysB3_RagdollWeight (54));
	physb3_ragdoll_stats_t stats;
	PhysB3_RagdollStats (world, body, &stats);
	/* A part for each joint with a bone, but the flame's, which is too short
	 * and carries none of the mesh; a hinge at each knee and elbow; every
	 * other part held to the one above it by a joint that turns any way. */
	CHECK (stats.bodies >= 15 && stats.bodies <= 20, "the man is %d parts", stats.bodies);
	CHECK (stats.hinges == 4, "the man has %d hinges, not his knees and elbows", stats.hinges);
	CHECK (stats.balls == stats.bodies - 1 - stats.hinges, "%d parts are held by %d hinges and %d other joints", stats.bodies, stats.hinges, stats.balls);
	CHECK (fabsf (stats.mass - weight) < 0.01f * weight, "the man weighs %g kg, not %g", stats.mass, weight);
	CHECK (stats.apart >= 1, "no parts that lie against each other are kept from colliding");
	/* Its pose before it has moved is the pose it was begun in, every joint
	 * of it: those that are parts, those carried by them, and the gun. */
	float now[JOINTS][12], worst = 0;
	PhysB3_RagdollPose (world, body, now);
	for (int j = 0; j < JOINTS; ++j)
		for (int k = 0; k < 12; ++k)
			worst = fmaxf (worst, fabsf (now[j][k] - pose[j][k]) / (k % 4 == 3 ? 1 : 0.01f));
	CHECK (worst < 0.01f, "the pose read back is %g units off the one it was begun in", worst);
	CHECK (PhysB3_RagdollAwake (world, body), "a body just begun is asleep");
	/* Taken out of the world, nothing of it is left there. */
	const b3WorldId id = PhysB3_WorldId (world);
	const int		bodies = b3World_GetCounters (id).bodyCount, joints = b3World_GetCounters (id).jointCount;
	CHECK (bodies == 1 + stats.bodies, "the world has %d bodies, not the floor and %d parts", bodies, stats.bodies);
	PhysB3_RemoveRagdoll (world, body);
	CHECK (b3World_GetCounters (id).bodyCount == 1 && b3World_GetCounters (id).jointCount == 0, "a body taken out leaves %d bodies and %d of its %d joints",
		b3World_GetCounters (id).bodyCount, b3World_GetCounters (id).jointCount, joints);
	PhysB3_Free (world);
}

static void TestFalls (void)
{
	physb3_t   *world = Floored ();
	float		pose[JOINTS][12];
	const float at[3] = {0, 0, 0}, still[3] = {0, 0, 0};
	Standing (at, pose);
	physb3_ragdoll_t *body = PhysB3_AddRagdoll (world, &rig, joint_kinds, (const float (*)[12])pose, still, radius, PhysB3_RagdollWeight (rig.reach));
	assert (body);
	/* Nudged, so that it goes over. */
	const float nudge[3] = {20, 10, 0};
	PhysB3_ShoveRagdoll (world, body, nudge, 1);
	const int steps = Rest (world, body, 72 * 20);
	printf ("a man fallen where he stood came to rest in %d steps\n", steps);
	CHECK (!PhysB3_RagdollAwake (world, body), "a man fallen where he stood is not at rest after 20 seconds");
	CHECK (steps < 72 * 8, "a man fallen where he stood took %d steps to come to rest", steps);
	Lying (world, body, "fallen where he stood");
	float root[3], mins[3], maxs[3];
	PhysB3_RagdollBounds (world, body, root, mins, maxs);
	CHECK (fabsf (root[0]) < 40 && fabsf (root[1]) < 40, "a man fallen where he stood lies with his hips at %g %g", root[0], root[1]);
	PhysB3_RemoveRagdoll (world, body);
	PhysB3_Free (world);
}

static void TestThrown (void)
{
	physb3_t   *world = Floored ();
	float		pose[JOINTS][12];
	const float at[3] = {0, 0, 0}, still[3] = {0, 0, 0};
	Standing (at, pose);
	physb3_ragdoll_t *body = PhysB3_AddRagdoll (world, &rig, joint_kinds, (const float (*)[12])pose, still, radius, PhysB3_RagdollWeight (rig.reach));
	assert (body);
	const float throw[3] = {400, 0, 200};
	PhysB3_ShoveRagdoll (world, body, throw, 1);
	CHECK (PhysB3_RagdollFastest (world, body) > 400, "a man thrown at 400 units a second goes %g", PhysB3_RagdollFastest (world, body));
	const int steps = Rest (world, body, 72 * 20);
	CHECK (!PhysB3_RagdollAwake (world, body), "a man thrown is not at rest after 20 seconds");
	Lying (world, body, "thrown");
	float root[3], mins[3], maxs[3];
	PhysB3_RagdollBounds (world, body, root, mins, maxs);
	CHECK (root[0] > 100 && fabsf (root[1]) < root[0] * 0.5f, "a man thrown along x lies with his hips at %g %g", root[0], root[1]);
	printf ("a man thrown at 400 units a second came to rest %.0f units away in %d steps\n", root[0], steps);
	/* The gun hangs from nothing that is simulated, and is carried by what
	 * held it, his right hand: as far from it as it was. */
	float now[JOINTS][12];
	PhysB3_RagdollPose (world, body, now);
	CHECK (fabsf (Apart (now[GUN], now[HAND_R]) - Apart (pose[GUN], pose[HAND_R])) < 0.05f, "the gun is %g from the hand that held it %g from it",
		Apart (now[GUN], now[HAND_R]), Apart (pose[GUN], pose[HAND_R]));
	/* Bones are the length they were. */
	float worst = 0;
	for (int j = 0; j < JOINTS; ++j)
		if (parents[j] >= HIP && j != FLAME) worst = fmaxf (worst, fabsf (Apart (now[j], now[parents[j]]) - Apart (pose[j], pose[parents[j]])));
	CHECK (worst < 0.5f, "a bone is %g units longer or shorter than it was", worst);
	PhysB3_RemoveRagdoll (world, body);
	PhysB3_Free (world);
}

/* A monster that dies is in its own box, which a player's and a monster's
 * is to Box3D: its body does not meet that box, and falls to the floor. */
static void TestInItsBox (void)
{
	physb3_t   *world = Floored ();
	const float box_min[3] = {-16, -16, 0}, box_max[3] = {16, 16, 56}, origin[3] = {0, 0, 0};
	const physb3_body_t monster = PhysB3_AddBox (world, box_min, box_max, origin, false);
	assert (monster >= 0);
	float		pose[JOINTS][12];
	const float at[3] = {0, 0, 0}, nudge[3] = {10, 0, 0};
	Standing (at, pose);
	physb3_ragdoll_t *body = PhysB3_AddRagdoll (world, &rig, joint_kinds, (const float (*)[12])pose, nudge, radius, PhysB3_RagdollWeight (rig.reach));
	assert (body);
	Rest (world, body, 72 * 20);
	Lying (world, body, "fallen in its own box");
	PhysB3_RemoveRagdoll (world, body);
	PhysB3_Free (world);
}

/* A body lying on a lift goes down with it, as fast as a lift goes, all of
 * it, and is not left in the air to fall after it. */
static void TestOnALift (void)
{
	physb3_t *world = PhysB3_Create (800);
	assert (world);
	const boxw_plane_t sides[6] = {{{1, 0, 0}, 64}, {{-1, 0, 0}, 64}, {{0, 1, 0}, 64}, {{0, -1, 0}, 64}, {{0, 0, 1}, 64}, {{0, 0, -1}, 64}};
	boxw_node_t		   nodes[6];
	for (int i = 0; i < 6; ++i)
		nodes[i] = (boxw_node_t){i, {-1, i + 1 < 6 ? i + 1 : -2}};
	boxw_t *cube = BoxWorld_Build (nodes, 6, sides, 6, 0, SOLID, 4096);
	assert (cube);
	const float	  near_min[3] = {-96, -96, -96}, near_max[3] = {96, 96, 96}, zero[3] = {0, 0, 0};
	float		  lift_at[3] = {0, 0, -64};
	physb3_body_t lift = PhysB3_AddModel (world, PHYSB3_MOVER, cube, near_min, near_max, lift_at, zero, 0, NULL);
	assert (lift >= 0);
	float pose[JOINTS][12];
	Standing (zero, pose);
	const float		  nudge[3] = {0, 15, 0};
	physb3_ragdoll_t *body = PhysB3_AddRagdoll (world, &rig, joint_kinds, (const float (*)[12])pose, nudge, radius, PhysB3_RagdollWeight (rig.reach));
	assert (body);
	Rest (world, body, 72 * 20);
	float root[3], mins[3], maxs[3];
	PhysB3_RagdollBounds (world, body, root, mins, maxs);
	CHECK (fabsf (mins[2]) < 0.35f, "a man fallen on a lift lies at %g, not on its top at 0", mins[2]);
	const float tall = maxs[2] - mins[2];
	/* Down 72 units at 150 a second. */
	float most_behind = 0, most_tall = 0, fastest = 0;
	while (lift_at[2] > -64 - 72)
	{
		lift_at[2] = fmaxf (lift_at[2] - 150 * TICK, -64 - 72);
		PhysB3_MoveTo (world, lift, lift_at, zero, TICK);
		PhysB3_RagdollSettle (world, body);
		PhysB3_Step (world, TICK);
		PhysB3_RagdollBounds (world, body, root, mins, maxs);
		most_behind = fmaxf (most_behind, mins[2] - (lift_at[2] + 64));
		most_tall = fmaxf (most_tall, maxs[2] - mins[2]);
		fastest = fmaxf (fastest, PhysB3_RagdollFastest (world, body));
	}
	printf ("a body %.1f tall on a lift going down at 150: left %.2f above it at most, %.1f tall at most, its fastest part %.0f\n", tall, most_behind, most_tall, fastest);
	CHECK (most_behind < 1.5f, "a body on a lift going down was left %g units above it", most_behind);
	CHECK (most_tall < tall + 4, "a body %g tall on a lift going down was %g tall", tall, most_tall);
	CHECK (fastest < 150 + 40, "a part of a body on a lift going down at 150 went %g", fastest);
	/* It stops at once, and the body stops with it, not on into it. */
	float before[JOINTS][12], after[JOINTS][12], went = 0;
	PhysB3_RagdollPose (world, body, before);
	PhysB3_MoveTo (world, lift, lift_at, zero, TICK);
	PhysB3_RagdollSettle (world, body);
	PhysB3_Step (world, TICK);
	PhysB3_RagdollPose (world, body, after);
	for (int j = 0; j < JOINTS; ++j)
		went = fmaxf (went, Apart (before[j], after[j]));
	CHECK (went < 0.5f, "a body on a lift that stopped at once went on %g units", went);
	Rest (world, body, 72 * 10);
	PhysB3_RagdollBounds (world, body, root, mins, maxs);
	CHECK (fabsf (mins[2] - (lift_at[2] + 64)) < 0.35f, "a body on a lift that has stopped lies at %g, not on it at %g", mins[2], lift_at[2] + 64);
	PhysB3_RemoveRagdoll (world, body);
	PhysB3_Free (world);
	BoxWorld_Free (cube);
}

int main (void)
{
	Rig ();
	TestMade ();
	TestFalls ();
	TestThrown ();
	TestInItsBox ();
	TestOnALift ();
	if (failures)
	{
		printf ("%d failed\n", failures);
		return 1;
	}
	printf ("ok\n");
	return 0;
}
