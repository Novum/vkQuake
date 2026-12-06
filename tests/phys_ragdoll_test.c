/* A ragdoll from a skeleton: which joints are simulated and how they are
 * held, a pose taken apart into particles and put together again, a limb
 * bent, a body dropped and thrown, and skeletons nothing can be made of. */
#include "phys_ragdoll.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A man of 24 joints, laid out as the game's soldier is: two joints that
 * carry no mesh at the top of the tree, a hip with two legs and a spine, a
 * chest with a neck and two arms, a flame that carries no mesh, and a gun
 * that hangs from the root and so from nothing simulated. */
enum { ROOT, CHARACTER, HIP, UPPER_LEG_L, LOWER_LEG_L, FOOT_L, UPPER_LEG_R, LOWER_LEG_R, FOOT_R, SPINE1, SPINE2, NECK, HEAD, SHOULDER_L, UPPER_ARM_L,
	LOWER_ARM_L, HAND_L, SHOULDER_R, UPPER_ARM_R, LOWER_ARM_R, HAND_R, FLAME, GUN, GUN_HANDLE, JOINTS };
static const int16_t parents[JOINTS] = {-1, 0, 1, 2, 3, 4, 2, 6, 7, 2, 9, 10, 11, 10, 13, 14, 15, 10, 17, 18, 19, 9, 0, 22};
static const float	 places[JOINTS][3] = {
	  {0, 0, 0},		 {0, -17, 5},	   {0, 0, 5},		  {-3.78f, -0.57f, 4.17f}, {-4.56f, 0.56f, -8.12f}, {-4.89f, -0.32f, -20.16f},
	  {3.78f, -0.57f, 4.17f}, {4.56f, 0.56f, -8.12f}, {4.89f, -0.32f, -20.16f}, {0, 0, 10},		   {0, -1.64f, 16.85f},	  {0, -1.86f, 23.65f},
	  {0, -0.88f, 25.62f},	 {-3.12f, -1.46f, 21.61f}, {-8.2f, -1.36f, 20.19f}, {-12.74f, -2.59f, 12.99f}, {-16.09f, -1.63f, 7.07f}, {3.12f, -1.46f, 21.61f},
	  {8.2f, -1.36f, 20.19f}, {12.74f, -2.59f, 12.99f}, {16.09f, -1.63f, 7.07f},  {0, -0.46f, 9.68f},	   {26.78f, 0, 1.23f},		 {23.51f, 0, 1.32f}};
static uint8_t skinned[JOINTS], kinds[JOINTS];
static float   bind[JOINTS][12];

static ragdoll_skeleton_t Man (void)
{
	for (int j = 0; j < JOINTS; ++j)
	{
		skinned[j] = j != ROOT && j != CHARACTER && j != FLAME;
		memset (bind[j], 0, sizeof (bind[j]));
		bind[j][0] = bind[j][5] = bind[j][10] = 1;
		bind[j][3] = places[j][0];
		bind[j][7] = places[j][1];
		bind[j][11] = places[j][2];
	}
	/* One joint is bound turned a quarter about z, as bones in a model are. */
	bind[HEAD][0] = 0; bind[HEAD][1] = -1; bind[HEAD][4] = 1; bind[HEAD][5] = 0;
	/* What its joints are called says which are hinges: the joint a lower
	 * leg or a lower arm begins at is, and the one an upper arm begins at,
	 * behind its collarbone, is not. */
	memset (kinds, RAGDOLL_JOINT_UNKNOWN, sizeof (kinds));
	kinds[LOWER_LEG_L] = kinds[LOWER_LEG_R] = kinds[LOWER_ARM_L] = kinds[LOWER_ARM_R] = RAGDOLL_JOINT_HINGE;
	kinds[UPPER_ARM_L] = kinds[UPPER_ARM_R] = kinds[UPPER_LEG_L] = kinds[UPPER_LEG_R] = kinds[HEAD] = kinds[NECK] = RAGDOLL_JOINT_BALL;
	ragdoll_skeleton_t s = {JOINTS, parents, (const float (*)[12])bind, skinned, kinds};
	return s;
}

/* A turn about an axis through the origin, and a move: a pose in the world. */
static void Turned (const float in[12], float out[12], float yaw, float pitch, const float move[3])
{
	const float cy = cosf (yaw), sy = sinf (yaw), cp = cosf (pitch), sp = sinf (pitch);
	const float r[9] = {cy * cp, -sy, cy * sp, sy * cp, cy, sy * sp, -sp, 0, cp};
	for (int row = 0; row < 3; ++row)
	{
		for (int column = 0; column < 4; ++column)
			out[row * 4 + column] = r[row * 3] * in[column] + r[row * 3 + 1] * in[4 + column] + r[row * 3 + 2] * in[8 + column];
		out[row * 4 + 3] += move[row];
	}
}

static float Differ (const float a[12], const float b[12])
{
	float most = 0;
	for (int k = 0; k < 12; ++k)
		if (fabsf (a[k] - b[k]) > most) most = fabsf (a[k] - b[k]);
	return most;
}

/* `v` turned about the unit direction `axis` by `angle`. */
static void About (const float axis[3], float angle, const float v[3], float out[3])
{
	const float c = cosf (angle), sn = sinf (angle), along = axis[0] * v[0] + axis[1] * v[1] + axis[2] * v[2];
	const float cross[3] = {axis[1] * v[2] - axis[2] * v[1], axis[2] * v[0] - axis[0] * v[2], axis[0] * v[1] - axis[1] * v[0]};
	for (int k = 0; k < 3; ++k)
		out[k] = v[k] * c + cross[k] * sn + axis[k] * along * (1 - c);
}

static bool Floor (void *user, uint32_t particle, const float from[3], const float to[3], float *fraction, float normal[3])
{
	(void)user;
	(void)particle;
	if (!(from[2] >= 0 && to[2] < 0)) return false;
	*fraction = from[2] / (from[2] - to[2]);
	normal[0] = normal[1] = 0;
	normal[2] = 1;
	return true;
}

int main (void)
{
	const ragdoll_skeleton_t man = Man ();
	static ragdoll_rig_t	 rig;
	assert (Ragdoll_BuildRig (&rig, &man));
	/* Every joint that carries mesh is a particle; the two at the top and
	 * the flame are carried, the first two by the hip, the body's root, and
	 * the flame by the spine it hangs from. The gun and its handle hang
	 * from nothing simulated: they are loose. */
	assert (rig.joint_count == JOINTS && rig.particle_count == 21 && rig.root == HIP);
	assert (rig.particle_of[ROOT] == -1 && rig.particle_of[CHARACTER] == -1 && rig.particle_of[FLAME] == -1 && rig.particle_of[HIP] == 0);
	assert (rig.rig_parent[ROOT] == HIP && rig.rig_parent[CHARACTER] == HIP && rig.rig_parent[FLAME] == SPINE1);
	assert (rig.rig_parent[HIP] == -1 && rig.rig_parent[LOWER_LEG_L] == UPPER_LEG_L && rig.rig_parent[GUN] == -1 && rig.rig_parent[GUN_HANDLE] == GUN);
	assert (rig.loose[GUN] && rig.loose[GUN_HANDLE] && !rig.loose[HIP] && !rig.loose[HAND_R] && !rig.loose[ROOT]);
	for (int j = 0; j < JOINTS; ++j)
		assert (rig.particle_of[j] < 0 || rig.joint_of[rig.particle_of[j]] == j);
	/* The hip and the chest are turned by two of the bones below them, a
	 * limb's joints by the one, and an end by none. */
	assert (rig.aim[HIP][0] >= 0 && rig.aim[HIP][1] >= 0 && rig.aim[SPINE2][1] >= 0 && rig.aim[UPPER_LEG_L][0] == LOWER_LEG_L && rig.aim[UPPER_LEG_L][1] == -1);
	assert (rig.aim[FOOT_L][0] == -1 && rig.aim[HEAD][0] == -1 && rig.aim[GUN][0] == GUN_HANDLE);
	assert (rig.reach > 25 && rig.reach < 30);
	/* Links: a rod for each of the 19 bones; a limit for each of the 15
	 * joints with two simulated joints above it; three rods each among the
	 * three joints that hang from the hip and from the chest. */
	assert (rig.link_count == 19 + 15 + 3 + 3);
	int rods = 0, limits = 0;
	for (uint32_t i = 0; i < rig.link_count; ++i)
	{
		assert (rig.links[i].a < rig.particle_count && rig.links[i].b < rig.particle_count && rig.links[i].shortest <= rig.links[i].longest);
		if (rig.links[i].shortest == rig.links[i].longest) ++rods;
		else
			++limits;
	}
	assert (rods == 25 && limits == 15);
	/* A knee folds to under half of the leg laid straight and no further
	 * than straight; the spine hardly at all. */
	for (uint32_t i = 0; i < rig.link_count; ++i)
	{
		const int a = rig.joint_of[rig.links[i].a], b = rig.joint_of[rig.links[i].b];
		if (a == FOOT_L && b == UPPER_LEG_L)
			assert (fabsf (rig.links[i].longest - (12.37f + 12.07f)) < 0.1f && fabsf (rig.links[i].shortest - 0.45f * rig.links[i].longest) < 0.01f);
		if (a == SPINE2 && b == HIP) assert (rig.links[i].shortest > 0.9f * 11.96f && rig.links[i].longest < 12.2f);
	}

	/* Hinges: the two knees and the two elbows, each hung from the three
	 * joints that fix how the hip or the chest above it is turned. A knee's
	 * axis runs from side to side, and the thigh above it is the bone the
	 * hinge says the turn of. */
	assert (rig.hinge_count == 4);
	for (uint32_t i = 0; i < rig.hinge_count; ++i)
	{
		const phys_hinge_t *h = &rig.hinges[i];
		const int			at = rig.joint_of[h->at], above = rig.joint_of[h->above], below = rig.joint_of[h->below];
		assert (at == LOWER_LEG_L || at == LOWER_LEG_R || at == LOWER_ARM_L || at == LOWER_ARM_R);
		assert (above == at - 1 && below == at + 1 && h->follows == -1 && h->over > 0 && h->over < 0.1f && rig.hinge_below[above] == (int)i);
		const int hub = at == LOWER_LEG_L || at == LOWER_LEG_R ? HIP : SPINE2;
		/* A thigh hardly turns about itself at the hip, 15 degrees either
		 * way; an upper arm turns freely at the shoulder, 60. */
		assert (fabsf (h->twist - (hub == HIP ? 0.268f : 1.732f)) < 1e-3f);
		assert (rig.joint_of[h->frame[0]] == hub && rig.joint_of[h->frame[1]] == rig.aim[hub][0] && rig.joint_of[h->frame[2]] == rig.aim[hub][1]);
		if (hub == HIP) assert (fabsf (rig.hinge_axis[i][0]) > 0.95f);
	}
	assert (rig.hinge_below[HIP] == -1 && rig.hinge_below[SHOULDER_L] == -1 && rig.hinge_below[LOWER_LEG_L] == -1 && rig.hinge_below[UPPER_LEG_L] >= 0);
	/* The chest turns only so far about the spine against the hip: 35
	 * degrees either way. What says how each is turned is the pair of joints
	 * hanging from it that lie furthest apart across the spine: the hips'
	 * two legs, the chest's two shoulders. */
	assert (rig.twist_count == 1 && rig.joint_of[rig.twists[0].low] == HIP && rig.joint_of[rig.twists[0].high] == SPINE2 && fabsf (rig.twists[0].limit - 0.61f) < 1e-3f);
	assert (rig.joint_of[rig.twists[0].low_pair[0]] == UPPER_LEG_L && rig.joint_of[rig.twists[0].low_pair[1]] == UPPER_LEG_R);
	assert (rig.joint_of[rig.twists[0].high_pair[0]] == SHOULDER_L && rig.joint_of[rig.twists[0].high_pair[1]] == SHOULDER_R);
	/* drawn, they lie the same way: nothing is turned */
	assert (fabsf (rig.twists[0].rest_cos - 1) < 1e-3f && fabsf (rig.twists[0].rest_sin) < 0.05f);
	{
		/* With nothing said of its joints, those drawn a little bent are
		 * hinges: the knees, and the shoulders and elbows, an elbow
		 * following the shoulder above it. Said to be none, there are none. */
		static ragdoll_rig_t other;
		ragdoll_skeleton_t	 plain = man;
		static uint8_t		 balls[JOINTS];
		plain.kinds = NULL;
		assert (Ragdoll_BuildRig (&other, &plain) && other.hinge_count == 6 && other.link_count == rig.link_count);
		int following = 0;
		for (uint32_t i = 0; i < other.hinge_count; ++i)
			if (other.hinges[i].follows >= 0)
			{
				assert (other.joint_of[other.hinges[i].at] == LOWER_ARM_L || other.joint_of[other.hinges[i].at] == LOWER_ARM_R);
				assert (other.joint_of[other.hinges[other.hinges[i].follows].at] == other.joint_of[other.hinges[i].at] - 1 && other.hinges[i].twist < 0.5f);
				++following;
			}
		assert (following == 2);
		memset (balls, RAGDOLL_JOINT_BALL, sizeof (balls));
		plain.kinds = balls;
		assert (Ragdoll_BuildRig (&other, &plain) && other.hinge_count == 0);
	}
	{
		/* A hand with fingers on it branches as a chest does, and is no part
		 * of the trunk for that: the arm it is on folds as a limb folds, and
		 * its elbow is a hinge. Of the two legs one is drawn bent at the knee
		 * and one all but straight, under two degrees: nothing being said of
		 * them, the bent knee is a hinge and the other, which hardly shows a
		 * way to bend, is not. */
		enum { PELVIS, BACK, CHEST, SKULL, ARM1, ARM2, HAND, FINGER1, FINGER2, LEG1, LEG2, FOOT, LEGB1, LEGB2, FOOTB, COUNT };
		static const int16_t up[COUNT] = {-1, PELVIS, BACK, CHEST, CHEST, ARM1, ARM2, HAND, HAND, PELVIS, LEG1, LEG2, PELVIS, LEGB1, LEGB2};
		static const float	 at[COUNT][3] = {{0, 0, 30}, {0, 0, 38}, {0, 0, 46}, {0, 0, 52}, {6, 0, 46}, {8, 1, 36}, {8, 0, 27}, {7, 0, 25}, {9, 0, 25},
			  {-4, 0, 29}, {-4, 1, 16}, {-4, 0, 3}, {4, 0, 29}, {4, 0.2f, 16}, {4, 0, 3}};
		static float		 where[COUNT][12];
		static uint8_t		 all[COUNT];
		static ragdoll_rig_t handed;
		for (int j = 0; j < COUNT; ++j)
		{
			all[j] = 1;
			where[j][0] = where[j][5] = where[j][10] = 1;
			where[j][3] = at[j][0];
			where[j][7] = at[j][1];
			where[j][11] = at[j][2];
		}
		const ragdoll_skeleton_t body = {COUNT, up, (const float (*)[12])where, all, NULL};
		assert (Ragdoll_BuildRig (&handed, &body) && handed.particle_count == COUNT);
		int elbow = 0, folds = 0, knee = 0;
		for (uint32_t i = 0; i < handed.hinge_count; ++i)
		{
			elbow += handed.joint_of[handed.hinges[i].at] == ARM2;
			knee += handed.joint_of[handed.hinges[i].at] == LEG2;
			assert (handed.joint_of[handed.hinges[i].at] != LEGB2);
		}
		for (uint32_t i = 0; i < handed.link_count; ++i)
		{
			const int a = handed.joint_of[handed.links[i].a], b = handed.joint_of[handed.links[i].b];
			if (a == HAND && b == ARM1) folds += handed.links[i].shortest < 0.5f * handed.links[i].longest;
			/* the back is still the trunk */
			if (a == CHEST && b == PELVIS) assert (handed.links[i].shortest > 0.9f * 16);
		}
		assert (elbow == 1 && knee == 1 && folds == 1 && handed.hinge_count == 2);
		/* Its chest against its pelvis, and nothing against its hand: a
		 * hand is no part of the trunk. Its chest has an arm and a head to
		 * say how it is turned. */
		assert (handed.twist_count == 1 && handed.joint_of[handed.twists[0].low] == PELVIS && handed.joint_of[handed.twists[0].high] == CHEST);
		assert (handed.joint_of[handed.twists[0].low_pair[0]] == LEG1 && handed.joint_of[handed.twists[0].low_pair[1]] == LEGB1);
	}

	/* A body begun in the bind pose and asked for its pose gives the bind
	 * pose back, for every joint, the carried and the loose among them. */
	static ragdoll_t body;
	static float	 pose[JOINTS][12], world[JOINTS][12];
	assert (Ragdoll_Start (&body, &rig, man.bind, NULL, 2.5f));
	assert (body.body.particle_count == 21 && body.body.link_count == rig.link_count + 2 * 3 && body.body.hinge_count == 4 && body.body.hinges == body.hinges);
	assert (body.body.twist_count == 1 && body.body.twists == body.twists && fabsf (Phys_TwistAngle (&body.body, 0)) < 1e-3f && Phys_WorstTwist (&body.body) == 0);
	memset (pose, 0x7f, sizeof (pose));
	Ragdoll_Pose (&body, &rig, pose);
	for (int j = 0; j < JOINTS; ++j)
		assert (Differ (pose[j], bind[j]) < 1e-4f);
	/* Begun turned and moved as a whole, it gives that back: the pose of a
	 * model standing somewhere in the world, facing some way and leaning. */
	const float move[3] = {300, -200, 64}, speed[3] = {10, 20, 30};
	for (int j = 0; j < JOINTS; ++j)
		Turned (bind[j], world[j], 0.9f, 0.3f, move);
	assert (Ragdoll_Start (&body, &rig, (const float (*)[12])world, speed, 2.5f));
	assert (body.particles[0].velocity[0] == 10 && body.particles[20].velocity[2] == 30 && body.particles[5].radius == 2.5f && body.particles[5].inverse_mass == 1);
	Ragdoll_Pose (&body, &rig, pose);
	for (int j = 0; j < JOINTS; ++j)
		assert (Differ (pose[j], world[j]) < 2e-3f);
	float middle[3], radius;
	Ragdoll_Bounds (&body, middle, &radius);
	assert (fabsf (middle[0] - 300) < 15 && fabsf (middle[1] + 200) < 15 && radius > 15 && radius < 40);

	/* Its bones: one for each joint of the body and the joint it hangs
	 * from, the gun's not among them. Each is two and a half thick, and
	 * they are kept a little under two thicknesses apart: the two thighs
	 * from each other, but not a collarbone from the spine it lies by. */
	{
		assert (rig.bone_count == 18 && body.body.bone_count == 18 && fabsf (body.body.bone_apart - 4.5f) < 1e-4f);
		int thigh_l = -1, thigh_r = -1, collar = -1, back = -1;
		for (uint32_t i = 0; i < rig.bone_count; ++i)
		{
			const int from = rig.joint_of[rig.bones[i][0]], to = rig.joint_of[rig.bones[i][1]];
			assert (rig.rig_parent[to] == from && !rig.loose[to] && body.bones[i].a == rig.bones[i][0] && body.bones[i].b == rig.bones[i][1]);
			if (to == LOWER_LEG_L) thigh_l = (int)i;
			if (to == LOWER_LEG_R) thigh_r = (int)i;
			if (to == SHOULDER_L) collar = (int)i;
			if (to == SPINE2) back = (int)i;
		}
		assert (thigh_l >= 0 && thigh_r >= 0 && collar >= 0 && back >= 0);
		assert (!((body.bones[thigh_l].lets >> thigh_r) & 1) && !((body.bones[thigh_r].lets >> thigh_l) & 1));
		assert (((body.bones[collar].lets >> back) & 1) || ((body.bones[back].lets >> collar) & 1));
		/* A foot thrown across at the other leg does not go through it:
		 * without the bones it would be well past. */
		for (int with = 0; with < 2; ++with)
		{
			phys_settings_t settings;
			Phys_DefaultSettings (&settings);
			settings.gravity[2] = 0;
			settings.rest_time = 1e9f;
			settings.rest_still = 0;
			assert (Ragdoll_Start (&body, &rig, man.bind, NULL, 2.5f));
			if (!with) Phys_SetBones (&body.body, NULL, 0, 0);
			float in = 0, furthest = -100;
			for (int i = 0; i < 36; ++i)
			{
				/* held by the hip and the chest, so that it is the leg that goes */
				for (uint32_t k = 0; k < body.body.particle_count; ++k)
				{
					const int j = rig.joint_of[k];
					if (j != LOWER_LEG_L && j != FOOT_L) body.particles[k].inverse_mass = 0;
				}
				if (i == 0) body.particles[rig.particle_of[FOOT_L]].velocity[0] = body.particles[rig.particle_of[LOWER_LEG_L]].velocity[0] = 200;
				Phys_Advance (&body.body, &settings, 1.0f / 72, NULL, NULL);
				if (Phys_WorstBones (&body.body) > in) in = Phys_WorstBones (&body.body);
				if (body.particles[rig.particle_of[FOOT_L]].position[0] > furthest) furthest = body.particles[rig.particle_of[FOOT_L]].position[0];
			}
			const float right = body.particles[rig.particle_of[FOOT_R]].position[0];
			printf ("a foot thrown across at the other leg, %s bones: it got to %.1f and the other is at %.1f; bones were %.2f in at most\n", with ? "with" : "without", furthest, right, in);
			if (with) assert (furthest < right - 3.5f && in < 1.5f);
			else
				assert (furthest > right + 2);
		}
		assert (Ragdoll_Start (&body, &rig, man.bind, NULL, 2.5f));
	}

	/* A knee bent: the lower leg and foot swung back a right angle about
	 * the knee's own axis, the way a knee goes. The shin and foot are where
	 * the particles are, the shin's joint is turned a right angle with them
	 * and the thigh's is not, and the foot, an end, lies as the shin lies. */
	{
		assert (Ragdoll_Start (&body, &rig, man.bind, NULL, 2.5f));
		const int	 hinge = rig.hinge_below[UPPER_LEG_L];
		const float *knee = places[LOWER_LEG_L], *was = rig.hinge_axis[hinge];
		phys_particle_t *foot = &body.particles[rig.particle_of[FOOT_L]];
		const float		 shin[3] = {places[FOOT_L][0] - knee[0], places[FOOT_L][1] - knee[1], places[FOOT_L][2] - knee[2]}, quarter = 1.5708f;
		float			 swung[3], upward[3];
		const float		 z[3] = {0, 0, 1};
		About (was, quarter, shin, swung);
		About (was, quarter, z, upward);
		for (int k = 0; k < 3; ++k)
			foot->position[k] = knee[k] + swung[k];
		/* back, not forward: the foot is behind the knee */
		assert (swung[1] < -10 && Phys_WorstHinge (&body.body) < 1e-3f);
		Ragdoll_Pose (&body, &rig, pose);
		assert (fabsf (pose[FOOT_L][3] - foot->position[0]) < 1e-4f && fabsf (pose[FOOT_L][7] - foot->position[1]) < 1e-4f && fabsf (pose[FOOT_L][11] - foot->position[2]) < 1e-4f);
		assert (Differ (pose[UPPER_LEG_L], bind[UPPER_LEG_L]) < 1e-3f && Differ (pose[HIP], bind[HIP]) < 1e-4f && Differ (pose[FOOT_R], bind[FOOT_R]) < 1e-4f);
		/* the shin's own z axis, which was up, is turned the quarter... */
		assert (fabsf (pose[LOWER_LEG_L][2] - upward[0]) < 1e-3f && fabsf (pose[LOWER_LEG_L][6] - upward[1]) < 1e-3f && fabsf (pose[LOWER_LEG_L][10] - upward[2]) < 1e-3f);
		assert (upward[1] > 0.95f);
		/* ...and the foot is turned the same. */
		assert (fabsf (pose[FOOT_L][6] - pose[LOWER_LEG_L][6]) < 1e-4f && fabsf (pose[FOOT_L][10] - pose[LOWER_LEG_L][10]) < 1e-4f);
		/* The foot swung out to the side, 12 degrees about the thigh: the
		 * thigh has turned about itself, as far as a hip lets it. It is
		 * drawn turned so, its knee's axis across the shin as the shin lies,
		 * and its knee still where it was. */
		const float *hip = places[UPPER_LEG_L];
		float		 thigh[3] = {knee[0] - hip[0], knee[1] - hip[1], knee[2] - hip[2]}, off[3] = {foot->position[0] - knee[0], foot->position[1] - knee[1], foot->position[2] - knee[2]};
		const float	 long_thigh = sqrtf (thigh[0] * thigh[0] + thigh[1] * thigh[1] + thigh[2] * thigh[2]), c = cosf (0.2094f), sn = sinf (0.2094f);
		for (int k = 0; k < 3; ++k)
			thigh[k] /= long_thigh;
		const float along = off[0] * thigh[0] + off[1] * thigh[1] + off[2] * thigh[2];
		const float cross[3] = {thigh[1] * off[2] - thigh[2] * off[1], thigh[2] * off[0] - thigh[0] * off[2], thigh[0] * off[1] - thigh[1] * off[0]};
		for (int k = 0; k < 3; ++k)
			foot->position[k] = knee[k] + off[k] * c + cross[k] * sn + thigh[k] * along * (1 - c);
		assert (Phys_WorstHinge (&body.body) < 1e-3f);
		Ragdoll_Pose (&body, &rig, pose);
		const float *m = pose[UPPER_LEG_L];
		const float	 drawn[3] = {m[0] * was[0] + m[1] * was[1] + m[2] * was[2], m[4] * was[0] + m[5] * was[1] + m[6] * was[2], m[8] * was[0] + m[9] * was[1] + m[10] * was[2]};
		const float	 lies[3] = {foot->position[0] - knee[0], foot->position[1] - knee[1], foot->position[2] - knee[2]};
		assert (fabsf (drawn[0] * lies[0] + drawn[1] * lies[1] + drawn[2] * lies[2]) < 0.05f);
		/* turned those 12 degrees from where it was drawn before */
		assert (fabsf (drawn[0] * was[0] + drawn[1] * was[1] + drawn[2] * was[2] - c) < 0.01f);
		assert (fabsf (pose[LOWER_LEG_L][3] - knee[0]) < 1e-4f && fabsf (pose[LOWER_LEG_L][11] - knee[2]) < 1e-4f && Differ (pose[UPPER_LEG_R], bind[UPPER_LEG_R]) < 0.03f);
	}

	/* Dropped from a little way up and shoved, it goes over, lies down on
	 * the floor and comes to rest: nothing under the floor, bones the length
	 * they were, joints within their limits, and no longer standing. */
	{
		const float up[3] = {0, 0, 40}, shove[3] = {160, 40, 60};
		for (int j = 0; j < JOINTS; ++j)
			Turned (bind[j], world[j], 0, 0, up);
		assert (Ragdoll_Start (&body, &rig, (const float (*)[12])world, NULL, 2.5f));
		const float before = body.particles[rig.particle_of[HEAD]].velocity[0];
		Ragdoll_Shove (&body, shove, 1.0f);
		/* the head is thrown twice as hard as the feet */
		assert (before == 0 && fabsf (body.particles[rig.particle_of[HEAD]].velocity[0] - 320) < 1 && fabsf (body.particles[rig.particle_of[FOOT_L]].velocity[0] - 160) < 1);
		phys_settings_t settings;
		Phys_DefaultSettings (&settings);
		int	  frames = 0;
		float worst = 0, fastest = 0, bent = 0, wrung = 0;
		for (; frames < 1500 && !body.body.resting; ++frames)
		{
			Phys_Advance (&body.body, &settings, 1.0f / 72, Floor, NULL);
			if (frames > 5 && Phys_WorstLink (&body.body) > worst) worst = Phys_WorstLink (&body.body);
			if (Phys_WorstHinge (&body.body) > bent) bent = Phys_WorstHinge (&body.body);
			if (fabsf (Phys_TwistAngle (&body.body, 0)) > wrung) wrung = fabsf (Phys_TwistAngle (&body.body, 0));
			for (uint32_t i = 0; i < body.body.particle_count; ++i)
			{
				const phys_particle_t *p = &body.particles[i];
				assert (isfinite (p->position[0] + p->position[1] + p->position[2]) && p->position[2] >= 0);
				const float speed2 = p->velocity[0] * p->velocity[0] + p->velocity[1] * p->velocity[1] + p->velocity[2] * p->velocity[2];
				if (speed2 > fastest) fastest = speed2;
			}
		}
		float lowest = 1000, highest = -1000;
		for (uint32_t i = 0; i < body.body.particle_count; ++i)
		{
			if (body.particles[i].position[2] < lowest) lowest = body.particles[i].position[2];
			if (body.particles[i].position[2] > highest) highest = body.particles[i].position[2];
		}
		Ragdoll_Bounds (&body, middle, &radius);
		printf ("man of %u particles, %u links and %u hinges: at rest after %d frames, %.1f to %.1f above the floor, %.0f from where it stood, worst link %.2f on the way and %.2f at rest, worst hinge %.2f and %.2f, never faster than %.0f\n",
			body.body.particle_count, body.body.link_count, body.body.hinge_count, frames, lowest, highest, sqrtf (middle[0] * middle[0] + middle[1] * middle[1]), worst,
			Phys_WorstLink (&body.body), bent, Phys_WorstHinge (&body.body), sqrtf (fastest));
		/* A knee or an elbow thrown the wrong way in the tumble is a few
		 * steps coming back, and is never far out; none is out at rest. */
		assert (bent < 8.0f && Phys_WorstHinge (&body.body) < 0.3f);
		/* Its chest was never wrung far round on its hips, and lies within
		 * what a spine turns. */
		printf ("its chest turned %.0f degrees on its hips at most, and lies turned %.0f\n", wrung * 57.29578f, Phys_TwistAngle (&body.body, 0) * 57.29578f);
		assert (wrung < 1.3f && fabsf (Phys_TwistAngle (&body.body, 0)) < 0.61f + 0.1f);
		assert (body.body.resting && frames < 1500 && lowest >= 2.0f && highest < 22 && worst < 3.0f && Phys_WorstLink (&body.body) < 0.6f && sqrtf (fastest) < 1200);
		assert (sqrtf (middle[0] * middle[0] + middle[1] * middle[1]) > 20);
		/* Its pose is still one a model can be skinned with: every joint
		 * turned by a proper rotation, and where its particle is. */
		Ragdoll_Pose (&body, &rig, pose);
		for (int j = 0; j < JOINTS; ++j)
		{
			const float *m = pose[j];
			for (int k = 0; k < 12; ++k) assert (isfinite (m[k]));
			const float det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * m[9] - m[5] * m[8]);
			assert (fabsf (det - 1) < 1e-3f && fabsf (m[0] * m[0] + m[4] * m[4] + m[8] * m[8] - 1) < 1e-3f);
			if (rig.particle_of[j] >= 0) assert (m[3] == body.particles[rig.particle_of[j]].position[0] && m[11] == body.particles[rig.particle_of[j]].position[2]);
		}
		/* The gun went with the hand it was nearest: it is still by it. */
		const float *gun = body.particles[rig.particle_of[GUN]].position, *hand = body.particles[rig.particle_of[HAND_R]].position;
		const float	 apart = sqrtf ((gun[0] - hand[0]) * (gun[0] - hand[0]) + (gun[1] - hand[1]) * (gun[1] - hand[1]) + (gun[2] - hand[2]) * (gun[2] - hand[2]));
		assert (apart < 16);
	}

	/* The man as the game has him. The flame by his spine carries some of the
	 * mesh and is a particle, half a unit from the spine it hangs from: it is
	 * no branch of the spine, the spine is not read from it, and the chest
	 * still turns only so far on the hips. His neck and his collarbones are
	 * said to be stiff: his head stays between his shoulders and his shoulders
	 * by his chest, where joints that turn any way leave the head folded back
	 * on the chest in most bodies that have come to rest. */
	{
		static uint8_t	  with_flame[JOINTS], said[JOINTS];
		static ragdoll_rig_t as_game, loose_necked;
		static ragdoll_t	 thrown;
		memcpy (with_flame, skinned, sizeof (with_flame));
		with_flame[FLAME] = 1;
		memcpy (said, kinds, sizeof (said));
		ragdoll_skeleton_t game = man;
		game.skinned = with_flame;
		assert (Ragdoll_BuildRig (&loose_necked, &game));
		assert (loose_necked.particle_of[FLAME] >= 0 && loose_necked.rig_parent[FLAME] == SPINE1);
		assert (loose_necked.aim[SPINE1][0] == SPINE2 && loose_necked.aim[SPINE1][1] == -1);
		assert (loose_necked.twist_count == 1 && loose_necked.joint_of[loose_necked.twists[0].low] == HIP && loose_necked.joint_of[loose_necked.twists[0].high] == SPINE2);
		assert (loose_necked.hinge_count == 4);
		said[NECK] = said[SHOULDER_L] = said[SHOULDER_R] = RAGDOLL_JOINT_STIFF;
		game.kinds = said;
		assert (Ragdoll_BuildRig (&as_game, &game));
		assert (as_game.twist_count == 1 && as_game.hinge_count == 4 && as_game.aim[SPINE1][1] == -1);
		/* The head is held to the chest and to both collarbones, an upper arm
		 * to the chest, the neck and the other collarbone: each within an
		 * eighth of where it was. */
		int held_head = 0, held_arm = 0;
		for (uint32_t i = 0; i < as_game.link_count; ++i)
		{
			const int	a = as_game.joint_of[as_game.links[i].a], b = as_game.joint_of[as_game.links[i].b];
			const float was = sqrtf (
				(places[a][0] - places[b][0]) * (places[a][0] - places[b][0]) + (places[a][1] - places[b][1]) * (places[a][1] - places[b][1]) +
				(places[a][2] - places[b][2]) * (places[a][2] - places[b][2]));
			const bool	near_bind = as_game.links[i].shortest > 0.87f * was && as_game.links[i].shortest < was && as_game.links[i].longest > was && as_game.links[i].longest < 1.13f * was;
			if (a == HEAD && (b == SPINE2 || b == SHOULDER_L || b == SHOULDER_R))
			{
				assert (near_bind);
				++held_head;
			}
			if (a == UPPER_ARM_L && (b == SPINE2 || b == NECK || b == SHOULDER_R))
			{
				assert (near_bind);
				++held_arm;
			}
		}
		assert (held_head == 3 && held_arm == 3);
		const float head_was = sqrtf (0.76f * 0.76f + 8.77f * 8.77f), arm_was = sqrtf (8.2f * 8.2f + 0.28f * 0.28f + 3.34f * 3.34f);
		phys_settings_t settings;
		Phys_DefaultSettings (&settings);
		int		 folded[2] = {0, 0}, out[2] = {0, 0}, rested[2] = {0, 0};
		float	 most_wrung = 0;
		uint32_t dice = 99;
		for (int throw = 0; throw < 60; ++throw)
		{
			dice = dice * 1664525u + 1013904223u;
			const float about = (float)(dice >> 8) / 16777216.0f * 6.2831853f;
			dice = dice * 1664525u + 1013904223u;
			const float hard = 80 + (float)(dice >> 8) / 16777216.0f * 320;
			const float up[3] = {0, 0, 30}, shove[3] = {cosf (about) * hard, sinf (about) * hard, 40};
			for (int j = 0; j < JOINTS; ++j)
				Turned (bind[j], world[j], about * 3, 0, up);
			for (int which = 0; which < 2; ++which)
			{
				const ragdoll_rig_t *of = which ? &as_game : &loose_necked;
				assert (Ragdoll_Start (&thrown, of, (const float (*)[12])world, NULL, 2.5f));
				Ragdoll_Shove (&thrown, shove, 1.0f);
				for (int frames = 0; frames < 2500 && !thrown.body.resting; ++frames)
					Phys_Advance (&thrown.body, &settings, 1.0f / 72, Floor, NULL);
				rested[which] += thrown.body.resting;
				const float *head = thrown.particles[of->particle_of[HEAD]].position, *chest = thrown.particles[of->particle_of[SPINE2]].position,
							*arm = thrown.particles[of->particle_of[UPPER_ARM_L]].position;
				const float head_is = sqrtf ((head[0] - chest[0]) * (head[0] - chest[0]) + (head[1] - chest[1]) * (head[1] - chest[1]) + (head[2] - chest[2]) * (head[2] - chest[2]));
				const float arm_is = sqrtf ((arm[0] - chest[0]) * (arm[0] - chest[0]) + (arm[1] - chest[1]) * (arm[1] - chest[1]) + (arm[2] - chest[2]) * (arm[2] - chest[2]));
				if (head_is < 0.85f * head_was) ++folded[which];
				if (fabsf (arm_is - arm_was) > 0.16f * arm_was) ++out[which];
				if (which && fabsf (Phys_TwistAngle (&thrown.body, 0)) > most_wrung) most_wrung = fabsf (Phys_TwistAngle (&thrown.body, 0));
			}
		}
		printf ("of 60 bodies thrown, %d with a neck that turns any way lie with the head folded and %d with a shoulder out of place; with a stiff neck and collarbones, %d and %d; the chest lies turned %.0f degrees at most\n",
			folded[0], out[0], folded[1], out[1], most_wrung * 57.29578f);
		assert (rested[0] == 60 && rested[1] == 60);
		assert (folded[0] > 20 && folded[1] == 0 && out[0] > 10 && out[1] == 0);
		assert (most_wrung < 0.61f + 0.1f);
	}

	/* Skeletons nothing can be made of. */
	{
		static ragdoll_rig_t none;
		ragdoll_skeleton_t	 bad = man;
		assert (!Ragdoll_BuildRig (&none, NULL) && !Ragdoll_BuildRig (NULL, &man));
		bad.joint_count = RAGDOLL_MOST_JOINTS + 1;
		assert (!Ragdoll_BuildRig (&none, &bad));
		bad = man;
		bad.joint_count = 0;
		assert (!Ragdoll_BuildRig (&none, &bad));
		static const int16_t backward[3] = {-1, 2, 0};
		static const float	 three[3][12] = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, {1, 0, 0, 5, 0, 1, 0, 0, 0, 0, 1, 0}, {1, 0, 0, 9, 0, 1, 0, 0, 0, 0, 1, 0}};
		static const uint8_t all[3] = {1, 1, 1}, nothing[3] = {0, 0, 0};
		ragdoll_skeleton_t	 small = {3, backward, three, all};
		assert (!Ragdoll_BuildRig (&none, &small));
		static const int16_t forward[3] = {-1, 0, 1};
		small.parents = forward;
		small.skinned = nothing;
		assert (!Ragdoll_BuildRig (&none, &small));
		small.skinned = all;
		assert (Ragdoll_BuildRig (&none, &small) && none.particle_count == 3 && none.link_count == 3 && none.root == 0);
		/* A chain in one line is turned by its one bone, and a pose with a
		 * place that is no number begins nothing. */
		static float lost[3][12];
		memcpy (lost, three, sizeof (lost));
		lost[1][3] = NAN;
		assert (!Ragdoll_Start (&body, &none, (const float (*)[12])lost, NULL, 1) && !Ragdoll_Start (&body, NULL, three, NULL, 1) && !Ragdoll_Start (NULL, &none, three, NULL, 1));
		assert (Ragdoll_Start (&body, &none, three, NULL, 1));
		body.particles[1].position[0] = 0; body.particles[1].position[2] = 5;
		body.particles[2].position[0] = 0; body.particles[2].position[2] = 9;
		static float stood[3][12];
		Ragdoll_Pose (&body, &none, stood);
		/* laid along x, stood up along z: its x axis points up */
		assert (fabsf (stood[0][8] - 1) < 1e-4f && fabsf (stood[1][8] - 1) < 1e-4f && fabsf (stood[2][8] - 1) < 1e-4f && fabsf (stood[2][11] - 9) < 1e-5f);
		Ragdoll_Pose (NULL, &none, stood);
		Ragdoll_Shove (NULL, three[0], 1);
		Ragdoll_Bounds (NULL, middle, &radius);
		assert (radius == 0);
	}
	puts ("PASS: ragdolls from skeletons");
	return 0;
}
