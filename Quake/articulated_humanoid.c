/* A humanoid built on the articulated rigid-body solver. See
 * articulated_humanoid.h. */
#include "articulated_humanoid.h"

#include <math.h>
#include <string.h>

/* The skeleton: a free pelvis and a tree of links. X forward, Y left, Z up.
 * Lengths are about the same as the ragdoll mannequin's, so the two bodies
 * stand the same height. Principal inertias are about the centre of mass in
 * the link's frame: [0] and [1] about the short axes, [2] about the long
 * (Z) axis, roughly m * L^2 / 12 and m * r^2 / 2 for a cylinder. */
static const art_linkdef_t g_links[HUMAN_LINKS] = {
	/* 0 pelvis: the free root, a flattened box */
	{.parent = -1, .com = {0, 0, -1}, .mass = 11.0f, .inertia = {70.0f, 70.0f, 100.0f}},
	/* 1 torso: the spine, a spherical joint */
	{.parent = 0, .joint_type = ART_SPHERICAL, .joint = {0, 0, 6}, .com = {0, 0, 4}, .mass = 13.0f, .inertia = {150.0f, 150.0f, 50.0f}},
	/* 2 head: the neck, a spherical joint */
	{.parent = 1, .joint_type = ART_SPHERICAL, .joint = {0, 0, 10}, .com = {0, 0, 1}, .mass = 3.5f, .inertia = {3.0f, 3.0f, 3.0f}},
	/* 3 upper arm left: the shoulder, a spherical joint */
	{.parent = 1, .joint_type = ART_SPHERICAL, .joint = {0, 7.6f, 5}, .com = {0, 0, -4}, .mass = 1.8f, .inertia = {13.0f, 13.0f, 2.0f}},
	/* 4 forearm left: the elbow, a revolute joint about left-right */
	{.parent = 3, .joint_type = ART_REVOLUTE, .joint = {0, 0, -9}, .axis = {0, 1, 0}, .com = {0, 0, -3.5f}, .mass = 1.2f, .inertia = {7.0f, 7.0f, 0.9f}},
	/* 5 upper arm right */
	{.parent = 1, .joint_type = ART_SPHERICAL, .joint = {0, -7.6f, 5}, .com = {0, 0, -4}, .mass = 1.8f, .inertia = {13.0f, 13.0f, 2.0f}},
	/* 6 forearm right */
	{.parent = 5, .joint_type = ART_REVOLUTE, .joint = {0, 0, -9}, .axis = {0, 1, 0}, .com = {0, 0, -3.5f}, .mass = 1.2f, .inertia = {7.0f, 7.0f, 0.9f}},
	/* 7 thigh left: the hip, a spherical joint */
	{.parent = 0, .joint_type = ART_SPHERICAL, .joint = {0, 3.4f, -2}, .com = {0, 0, -6}, .mass = 5.5f, .inertia = {80.0f, 80.0f, 11.0f}},
	/* 8 shin left: the knee, a revolute joint about left-right */
	{.parent = 7, .joint_type = ART_REVOLUTE, .joint = {0, 0, -13}, .axis = {0, 1, 0}, .com = {0, 0, -5}, .mass = 2.8f, .inertia = {35.0f, 35.0f, 3.0f}},
	/* 9 foot left: welded to the shin */
	{.parent = 8, .joint_type = ART_FIXED, .joint = {0, 0, -12}, .com = {1, 0, -1}, .mass = 0.9f, .inertia = {0.9f, 0.9f, 0.4f}},
	/* 10 thigh right */
	{.parent = 0, .joint_type = ART_SPHERICAL, .joint = {0, -3.4f, -2}, .com = {0, 0, -6}, .mass = 5.5f, .inertia = {80.0f, 80.0f, 11.0f}},
	/* 11 shin right */
	{.parent = 10, .joint_type = ART_REVOLUTE, .joint = {0, 0, -13}, .axis = {0, 1, 0}, .com = {0, 0, -5}, .mass = 2.8f, .inertia = {35.0f, 35.0f, 3.0f}},
	/* 12 foot right: welded to the shin */
	{.parent = 11, .joint_type = ART_FIXED, .joint = {0, 0, -12}, .com = {1, 0, -1}, .mass = 0.9f, .inertia = {0.9f, 0.9f, 0.4f}},
};

/* Collision spheres: the feet carry the body on the ground, and the torso and
 * limbs catch a fall. */
static const art_sphere_t g_spheres[] = {
	{HUMAN_FOOT_L, {0, 0, -1}, 2.0f},
	{HUMAN_FOOT_R, {0, 0, -1}, 2.0f},
	{HUMAN_PELVIS, {0, 0, 0}, 4.0f},
	{HUMAN_TORSO, {0, 0, 4}, 4.0f},
	{HUMAN_HEAD, {0, 0, 1}, 2.0f},
	{HUMAN_THIGH_L, {0, 0, -6}, 3.0f},
	{HUMAN_THIGH_R, {0, 0, -6}, 3.0f},
	{HUMAN_SHIN_L, {0, 0, -5}, 2.5f},
	{HUMAN_SHIN_R, {0, 0, -5}, 2.5f},
	{HUMAN_UPPERARM_L, {0, 0, -4}, 2.0f},
	{HUMAN_UPPERARM_R, {0, 0, -4}, 2.0f},
	{HUMAN_FOREARM_L, {0, 0, -3.5f}, 1.8f},
	{HUMAN_FOREARM_R, {0, 0, -3.5f}, 1.8f},
};
#define HUMAN_NUM_SPHERES ((int)(sizeof (g_spheres) / sizeof (g_spheres[0])))

const art_linkdef_t *Humanoid_Definition (void)
{
	return g_links;
}

void Humanoid_Init (humanoid_t *h, const float root[3], float yaw)
{
	if (!h) return;
	memset (h, 0, sizeof (*h));
	Art_Init (&h->body, g_links, HUMAN_LINKS, true);
	for (int k = 0; k < 3; ++k)
		h->body.root_pos[k] = h->home[k] = root ? root[k] : 0;
	h->home_yaw = yaw;
	h->body.root_quat[2] = sinf (yaw * 0.5f);
	h->body.root_quat[3] = cosf (yaw * 0.5f);

	/* The feet on the ground, the body not falling through it. */
	h->body.num_spheres = HUMAN_NUM_SPHERES;
	memcpy (h->body.spheres, g_spheres, sizeof (g_spheres));
	h->body.ground_z = 0.0f;
	h->body.contact_k = 12000.0f;
	h->body.contact_d = 1000.0f;
	h->body.contact_mu = 1.0f;

	/* Strong enough to hold the body up against gravity: a natural frequency
	 * of sqrt(200) ~ 14 rad/s, critically damped. The solver scales this by
	 * each link's inertia about its joint. */
	h->body.kp = 200.0f;
	h->body.kd = 28.0f;

	/* The reference pose: knees a little bent; everything else at the bind. */
	h->body.target[HUMAN_SHIN_L] = 0.15f;
	h->body.target[HUMAN_SHIN_R] = 0.15f;
}

void Humanoid_Reset (humanoid_t *h)
{
	if (!h) return;
	const float home[3] = {h->home[0], h->home[1], h->home[2]};
	const float yaw = h->home_yaw;
	Humanoid_Init (h, home, yaw);
}

void Humanoid_Step (humanoid_t *h, float dt)
{
	if (!h) return;
	Art_Step (&h->body, dt);
}

void Humanoid_SetTargetAngle (humanoid_t *h, int link, float angle)
{
	if (!h || link < 0 || link >= HUMAN_LINKS) return;
	h->body.target[link] = angle;
}

void Humanoid_SetTargetQuat (humanoid_t *h, int link, const float q[4])
{
	if (!h || link < 0 || link >= HUMAN_LINKS) return;
	const float len = sqrtf (q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	if (len < 1e-6f) return;
	for (int k = 0; k < 4; ++k)
		h->body.ball_target[link][k] = q[k] / len;
}

void Humanoid_LinkTransform (const humanoid_t *h, int link, float pos[3], float quat[4])
{
	if (!h || !pos || !quat || link < 0 || link >= HUMAN_LINKS) return;
	Art_LinkTransform (&h->body, link, pos, quat);
}

void Humanoid_SetActions (humanoid_t *h, const float *action)
{
	if (!h || !action) return;
	int k = 0;
	for (int i = 1; i < HUMAN_LINKS; ++i)
	{
		if (h->body.def[i].joint_type == ART_SPHERICAL)
		{
			Art_RotVecQuat (&action[k], h->body.ball_target[i]);
			k += 3;
		}
		else if (h->body.def[i].joint_type == ART_REVOLUTE)
		{
			h->body.target[i] = action[k];
			k += 1;
		}
	}
}

void Humanoid_Observe (const humanoid_t *h, float *obs)
{
	if (!h || !obs) return;
	for (int k = 0; k < 3; ++k)
	{
		obs[HUMAN_OBS_ROOT + k] = h->body.root_pos[k];
		obs[HUMAN_OBS_ROOTVEL + k] = h->body.root_linvel[k];
		obs[HUMAN_OBS_ROOTANGVEL + k] = h->body.root_angvel[k];
	}
	for (int k = 0; k < 4; ++k)
		obs[HUMAN_OBS_ROOTQ + k] = h->body.root_quat[k];
	int p = HUMAN_OBS_JOINTPOS, v = HUMAN_OBS_JOINTVEL;
	for (int i = 1; i < HUMAN_LINKS; ++i)
	{
		if (h->body.def[i].joint_type == ART_SPHERICAL)
		{
			Art_QuatLog (h->body.ball_q[i], &obs[p]);
			p += 3;
			for (int k = 0; k < 3; ++k)
				obs[v + k] = h->body.ball_omega[i][k];
			v += 3;
		}
		else if (h->body.def[i].joint_type == ART_REVOLUTE)
		{
			obs[p++] = h->body.q[i];
			obs[v++] = h->body.qdot[i];
		}
	}
	const int ends[5] = {HUMAN_FOOT_L, HUMAN_FOOT_R, HUMAN_FOREARM_L, HUMAN_FOREARM_R, HUMAN_HEAD};
	for (int e = 0; e < 5; ++e)
	{
		float pos[3], quat[4];
		Humanoid_LinkTransform (h, ends[e], pos, quat);
		for (int k = 0; k < 3; ++k)
			obs[HUMAN_OBS_EE + e * 3 + k] = pos[k] - h->body.root_pos[k];
	}
}
