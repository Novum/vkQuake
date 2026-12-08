/* Throws a model's own skeleton many ways and says how each joint is drawn
 * when the body has come to rest. Not one of the unit tests: it needs the
 * game's models.
 *
 *   python3 tests/ragdoll_probe_skeletons.py /path/to/id1/pak0.pak /tmp/skeletons
 *   cc -O2 -IQuake -o /tmp/ragdoll_probe tests/ragdoll_probe.c Quake/phys_ragdoll.c Quake/phys_body.c -lm
 *   /tmp/ragdoll_probe /tmp/skeletons/soldier.txt [throws] [how]
 *
 * The same throws of a ragdoll of rigid bodies by Box3D, phys_box3d_ragdoll.h,
 * from a probe built with PROBE_BOX3D and the build's Box3D library:
 *
 *   cc -O2 -DPROBE_BOX3D -IQuake -IThirdParty/box3d/include -o /tmp/ragdoll_probe_b3 tests/ragdoll_probe.c \
 *      Quake/phys_ragdoll.c Quake/phys_body.c Quake/phys_box3d.c Quake/phys_box3d_ragdoll.c Quake/box_world.c \
 *      build/libbox3d.a -lm -lpthread
 *
 * `how` is 0 for thrown across a floor, 1 for thrown at a step 24 high, and
 * 2 for falling where it stands.
 *
 * For each joint it gives how far the joint is wrung about the bone from the
 * joint above it, which is what pinches a mesh, and how far it is turned in
 * all against that joint. The first is only a twist where the two bones lie
 * much along one line, as along a spine: a hip swung forward turns about the
 * bone across the pelvis and is not wrung. It also says how many bodies
 * never came to rest and how high the highest joint of a body lies.
 *
 * What a joint is said to be goes by its name as the server has it
 * (SV_Ragdoll_JointKinds in Quake/sv_ragdoll.c): keep the two in step. */
#include "phys_ragdoll.h"
#ifdef PROBE_BOX3D
#include "phys_box3d_ragdoll.h"
#endif
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MOST RAGDOLL_MOST_JOINTS
static char	   names[MOST][32];
static int16_t parents[MOST];
static float   bind[MOST][12];
static uint8_t skinned[MOST], kinds[MOST];
static int	   count;
static float   step_at; /* where the step's face is, or far off for none */

static uint32_t seed = 12345;
static float	chance (void)
{
	seed = seed * 1664525u + 1013904223u;
	return (float)(seed >> 8) / 16777216.0f;
}

/* A floor, and a block 24 high beyond a face across x. */
static bool World (void *user, uint32_t particle, const float from[3], const float to[3], float *fraction, float normal[3])
{
	(void)user;
	(void)particle;
	float best = 2;
	if (from[2] >= 0 && to[2] < 0)
	{
		best = from[2] / (from[2] - to[2]);
		normal[0] = normal[1] = 0;
		normal[2] = 1;
	}
	if (from[0] <= step_at && to[0] > step_at)
	{
		const float f = (step_at - from[0]) / (to[0] - from[0]);
		if (from[2] + (to[2] - from[2]) * f < 24 && f < best)
		{
			best = f;
			normal[0] = -1;
			normal[1] = normal[2] = 0;
		}
	}
	if (from[2] >= 24 && to[2] < 24)
	{
		const float f = (from[2] - 24) / (from[2] - to[2]);
		if (from[0] + (to[0] - from[0]) * f > step_at && f < best)
		{
			best = f;
			normal[0] = normal[1] = 0;
			normal[2] = 1;
		}
	}
	if (best > 1) return false;
	*fraction = best;
	return true;
}

static void Lower (const char *name, char out[32])
{
	size_t n = 0;
	for (; name[n] && n < 31; ++n)
		out[n] = (char)tolower ((unsigned char)name[n]);
	out[n] = 0;
}

static void Kinds (void)
{
	static const char *const hinges[] = {"lower", "calf", "shin", "forearm", "knee", "elbow"};
	static const char *const stiff[] = {"neck", "clav", "collar"};
	static const char *const balls[] = {"upper", "thigh", "shoulder", "tail", "tentacle", "spine", "head", "jaw", "hand", "wrist"};
	for (int j = 0; j < count; ++j)
	{
		char lower[32];
		Lower (names[j], lower);
		kinds[j] = RAGDOLL_JOINT_UNKNOWN;
		for (size_t i = 0; i < sizeof (balls) / sizeof (balls[0]); ++i)
			if (strstr (lower, balls[i])) kinds[j] = RAGDOLL_JOINT_BALL;
		for (size_t i = 0; i < sizeof (stiff) / sizeof (stiff[0]); ++i)
			if (strstr (lower, stiff[i])) kinds[j] = RAGDOLL_JOINT_STIFF;
		for (size_t i = 0; i < sizeof (hinges) / sizeof (hinges[0]); ++i)
			if (strstr (lower, hinges[i])) kinds[j] = RAGDOLL_JOINT_HINGE;
	}
	for (int j = 0; j < count; ++j)
	{
		char lower[32];
		Lower (names[j], lower);
		if (kinds[j] != RAGDOLL_JOINT_BALL || !strstr (lower, "shoulder")) continue;
		for (int child = j + 1; child < count; ++child)
		{
			if (parents[child] != j || kinds[child] == RAGDOLL_JOINT_HINGE) continue;
			for (int below = child + 1; below < count; ++below)
				if (parents[below] == child) kinds[j] = RAGDOLL_JOINT_STIFF;
		}
	}
}

/* How a joint's part of the mesh has been turned from the bind pose. */
static void Turn (const float pose[12], const float bound[12], float out[9])
{
	for (int r = 0; r < 3; ++r)
		for (int c = 0; c < 3; ++c)
		{
			float v = 0;
			for (int k = 0; k < 3; ++k)
				v += pose[r * 4 + k] * bound[c * 4 + k];
			out[r * 3 + c] = v;
		}
}

int main (int argc, char **argv)
{
	FILE *f = argc > 1 ? fopen (argv[1], "r") : NULL;
	if (!f || fscanf (f, "%d", &count) != 1 || count < 1 || count > MOST)
	{
		puts ("usage: ragdoll_probe skeleton.txt [throws] [0 thrown | 1 at a step | 2 falls where it stands]");
		return 2;
	}
	const int throws = argc > 2 ? atoi (argv[2]) : 400, how = argc > 3 ? atoi (argv[3]) : 0;
	for (int j = 0; j < count; ++j)
	{
		int	  parent, weighted;
		float p[3], q[3];
		if (fscanf (f, "%31s %d %f %f %f %f %f %f %d", names[j], &parent, &p[0], &p[1], &p[2], &q[0], &q[1], &q[2], &weighted) != 9) return 2;
		parents[j] = (int16_t)parent;
		skinned[j] = (uint8_t)weighted;
		const float w2 = 1 - q[0] * q[0] - q[1] * q[1] - q[2] * q[2], w = w2 > 0 ? -sqrtf (w2) : 0, x = q[0], y = q[1], z = q[2];
		const float m[12] = {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), p[0], 2 * (x * y + z * w), 1 - 2 * (x * x + z * z),
			2 * (y * z - x * w), p[1], 2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y), p[2]};
		memcpy (bind[j], m, sizeof (m));
	}
	fclose (f);
	Kinds ();
	static ragdoll_rig_t rig;
#ifndef PROBE_BOX3D
	static ragdoll_t body;
#endif
	const ragdoll_skeleton_t skeleton = {(uint32_t)count, parents, (const float (*)[12])bind, skinned, kinds};
	if (!Ragdoll_BuildRig (&rig, &skeleton))
	{
		puts ("no rig can be made of it");
		return 1;
	}
	printf ("%u particles, %u links, %u hinges, %u twist limits; the body hangs from %s\n", rig.particle_count, rig.link_count, rig.hinge_count, rig.twist_count, names[rig.root]);
	for (uint32_t t = 0; t < rig.twist_count; ++t)
		printf (" %s turns only so far on %s, measured across %s and %s against %s and %s\n", names[rig.joint_of[rig.twists[t].high]], names[rig.joint_of[rig.twists[t].low]],
			names[rig.joint_of[rig.twists[t].high_pair[0]]], names[rig.joint_of[rig.twists[t].high_pair[1]]], names[rig.joint_of[rig.twists[t].low_pair[0]]],
			names[rig.joint_of[rig.twists[t].low_pair[1]]]);
#ifdef PROBE_BOX3D
	(void)World; /* Box3D has a floor and a step of its own */
	/* Quake's gravity, a floor, and the step when there is one. */
	physb3_t	*b3 = PhysB3_Create (800);
	const float	 floor_low[3] = {-8192, -8192, -64}, floor_high[3] = {8192, 8192, 0};
	physb3_body_t step = -1;
	const float	 radius = fminf (6, fmaxf (2, rig.reach * 0.09f));
	PhysB3_AddStill (b3, floor_low, floor_high);
	printf ("Box3D: limbs %.2f thick\n", radius);
#endif
	static float world[MOST][12], pose[MOST][12];
	float		 worst_twist[MOST] = {0}, sum_twist[MOST] = {0}, worst_turn[MOST] = {0}, sum_turn[MOST] = {0}, sum_high = 0;
	int			 wrung[MOST] = {0}, turned[MOST] = {0}, unrested = 0, slowest = 0, high = 0;
	long		 all_frames = 0;
	float		 worst_gap = 0, worst_limit = 0;
	phys_settings_t settings;
	Phys_DefaultSettings (&settings);
	for (int throw = 0; throw < throws; ++throw)
	{
		const float yaw = chance () * 6.2831853f, c = cosf (yaw), s = sinf (yaw), up = how == 2 ? 0.5f : 2 + chance () * 30;
		float		lowest = 1e9f;
		for (int j = 0; j < count; ++j)
			if (rig.particle_of[j] >= 0 && bind[j][11] < lowest) lowest = bind[j][11];
		for (int j = 0; j < count; ++j)
		{
			const float *m = bind[j];
			float		*o = world[j];
			for (int column = 0; column < 4; ++column)
			{
				o[column] = c * m[column] - s * m[4 + column];
				o[4 + column] = s * m[column] + c * m[4 + column];
				o[8 + column] = m[8 + column];
			}
			o[11] += up - lowest + 2.5f;
		}
		step_at = how == 1 ? 20 + chance () * 40 : 1e9f;
		const float about = chance () * 6.2831853f, hard = how == 2 ? chance () * 30 : 60 + chance () * 400;
		const float shove[3] = {how == 1 ? fabsf (cosf (about)) * hard : cosf (about) * hard, sinf (about) * hard, how == 2 ? 0 : chance () * 200 - 40};
		int frames = 0;
#ifdef PROBE_BOX3D
		if (step >= 0) PhysB3_Remove (b3, step);
		step = -1;
		if (how == 1)
		{
			const float low[3] = {step_at, -8192, -1}, high[3] = {8192, 8192, 24};
			step = PhysB3_AddStill (b3, low, high);
		}
		physb3_ragdoll_t *ragdoll = PhysB3_AddRagdoll (b3, &rig, kinds, (const float (*)[12])world, NULL, radius, PhysB3_RagdollWeight (rig.reach));
		if (!ragdoll)
		{
			puts ("no Box3D ragdoll can be made of it");
			return 1;
		}
		if (!throw)
		{
			physb3_ragdoll_stats_t made;
			PhysB3_RagdollStats (b3, ragdoll, &made);
			printf ("Box3D: %d parts, %d hinges, %d other joints, %d pairs kept from colliding, %.1f kg\n", made.bodies, made.hinges, made.balls, made.apart, made.mass);
		}
		PhysB3_ShoveRagdoll (b3, ragdoll, shove, 1.0f);
		for (; frames < 2500 && PhysB3_RagdollAwake (b3, ragdoll); ++frames)
		{
			PhysB3_RagdollSettle (b3, ragdoll);
			PhysB3_Step (b3, 1.0f / 72);
		}
		if (PhysB3_RagdollAwake (b3, ragdoll)) ++unrested;
		PhysB3_RagdollPose (b3, ragdoll, pose);
		physb3_ragdoll_stats_t after;
		PhysB3_RagdollStats (b3, ragdoll, &after);
		worst_gap = fmaxf (worst_gap, after.worst_gap);
		worst_limit = fmaxf (worst_limit, after.worst_limit);
		PhysB3_RemoveRagdoll (b3, ragdoll);
		float top = 0;
		int	  topmost = 0;
		for (int j = 0; j < count; ++j)
			if (rig.particle_of[j] >= 0 && !rig.loose[j] && pose[j][11] > top) top = pose[j][11], topmost = j;
		if (top > 12 && getenv ("PROBE_HIGH")) printf (" throw %d: %s lies %.1f up\n", throw, names[topmost], top);
#else
		Ragdoll_Start (&body, &rig, (const float (*)[12])world, NULL, 2.5f);
		Ragdoll_Shove (&body, shove, 1.0f);
		for (; frames < 2500 && !body.body.resting; ++frames)
			Phys_Advance (&body.body, &settings, 1.0f / 72, World, NULL);
		if (!body.body.resting) ++unrested;
		float top = 0;
		for (uint32_t i = 0; i < body.body.particle_count; ++i)
			if (!rig.loose[rig.joint_of[i]] && body.particles[i].position[2] > top) top = body.particles[i].position[2];
		Ragdoll_Pose (&body, &rig, pose);
#endif
		all_frames += frames;
		if (frames > slowest) slowest = frames;
		sum_high += top;
		if (top > 12) ++high;
		for (int j = 0; j < count; ++j)
		{
			int p = parents[j];
			if (p < 0 || rig.particle_of[j] < 0) continue;
			while (p >= 0 && rig.particle_of[p] < 0)
				p = parents[p];
			if (p < 0) continue;
			float above[9], own[9], q[9];
			Turn (pose[p], bind[p], above);
			Turn (pose[j], bind[j], own);
			for (int r = 0; r < 3; ++r)
				for (int column = 0; column < 3; ++column)
				{
					float v = 0;
					for (int k = 0; k < 3; ++k)
						v += above[k * 3 + r] * own[k * 3 + column];
					q[r * 3 + column] = v;
				}
			float		a[3] = {bind[j][3] - bind[p][3], bind[j][7] - bind[p][7], bind[j][11] - bind[p][11]};
			const float length = sqrtf (a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
			if (length < 1e-4f) continue;
			for (int k = 0; k < 3; ++k)
				a[k] /= length;
			const float qw = sqrtf (fmaxf (0, 1 + q[0] + q[4] + q[8])) * 0.5f;
			float		twist = 180, turn = 180;
			if (qw > 1e-4f)
			{
				const float along = ((q[7] - q[5]) * a[0] + (q[2] - q[6]) * a[1] + (q[3] - q[1]) * a[2]) / (4 * qw);
				twist = fabsf (2 * atan2f (along, qw)) * 57.29578f;
				if (twist > 180) twist = 360 - twist;
				turn = 2 * acosf (fminf (1, qw)) * 57.29578f;
			}
			sum_twist[j] += twist;
			sum_turn[j] += turn;
			if (twist > worst_twist[j]) worst_twist[j] = twist;
			if (turn > worst_turn[j]) worst_turn[j] = turn;
			if (twist > 45) ++wrung[j];
			if (turn > 60) ++turned[j];
		}
	}
	printf ("%d bodies: %d never came to rest; %ld frames to rest on the whole, %d at the most; the highest joint lies at %.1f on the whole, and over 12 in %d\n", throws, unrested,
		all_frames / throws, slowest, sum_high / throws, high);
#ifdef PROBE_BOX3D
	printf ("Box3D: at rest, a joint was %.2f units apart at worst and %.1f degrees past its limit\n", worst_gap, worst_limit);
#endif
	puts ("joint          wrung about the bone above: mean, worst, over 45 | turned in all: mean, worst, over 60");
	for (int j = 0; j < count; ++j)
		if (rig.particle_of[j] >= 0 && parents[j] >= 0 && !rig.loose[j])
			printf ("%-14s %5.1f %5.1f %4d | %5.1f %5.1f %4d%s\n", names[j], sum_twist[j] / throws, worst_twist[j], wrung[j], sum_turn[j] / throws, worst_turn[j], turned[j],
				kinds[j] == RAGDOLL_JOINT_STIFF ? "  stiff" : kinds[j] == RAGDOLL_JOINT_HINGE ? "  hinge" : "");
	return 0;
}
