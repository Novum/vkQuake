/* A mannequin built on the ragdoll solver: a body with real joints. See
 * mannequin.h. */
#include "mannequin.h"

#include <math.h>
#include <string.h>

/* ---- the skeleton ----
 * X is forward, Y the left, Z up, as the engine has them. The pelvis is the
 * root; the arms are out to the sides in the bind pose. The knees and elbows
 * are drawn a little bent, so that the ragdoll's hinges can be read from
 * them. */
static const mannequin_jointdef_t g_joints[MANNEQUIN_JOINTS] = {
	{"pelvis", -1, {0, 0, 0}},
	{"spine", 0, {0, 0, 6}},
	{"chest", 1, {0, 0, 8}},
	{"neck", 2, {0, 0, 8}},
	{"head", 3, {0, 0, 3}},
	{"upperarm_l", 2, {0, 7.6, 0}},
	{"forearm_l", 5, {0, 0.8, -9}},
	{"hand_l", 6, {0, 0.4, -8}},
	{"upperarm_r", 2, {0, -7.6, 0}},
	{"forearm_r", 8, {0, -0.8, -9}},
	{"hand_r", 9, {0, -0.4, -8}},
	{"thigh_l", 0, {0, 3.4, -2}},
	{"shin_l", 11, {1.0, 0, -12.9}},
	{"foot_l", 12, {0, 0, -11.5}},
	{"thigh_r", 0, {0, -3.4, -2}},
	{"shin_r", 14, {1.0, 0, -12.9}},
	{"foot_r", 15, {0, 0, -11.5}},
};

const mannequin_jointdef_t *Mannequin_Definition (void)
{
	return g_joints;
}

/* ---- quaternions, (x, y, z, w) ---- */

static void mq_identity (float q[4])
{
	q[0] = q[1] = q[2] = 0;
	q[3] = 1;
}

static void mq_from_yaw (float q[4], float yaw)
{
	q[0] = q[1] = 0;
	q[2] = sinf (yaw * 0.5f);
	q[3] = cosf (yaw * 0.5f);
}

static void mq_conj (float o[4], const float q[4])
{
	o[0] = -q[0];
	o[1] = -q[1];
	o[2] = -q[2];
	o[3] = q[3];
}

static void mq_mul (float o[4], const float a[4], const float b[4])
{
	const float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
	const float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
	const float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
	const float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
	o[0] = x;
	o[1] = y;
	o[2] = z;
	o[3] = w;
}

static void mq_rotate (float o[3], const float q[4], const float v[3])
{
	const float t[3] = {2 * (q[1] * v[2] - q[2] * v[1]), 2 * (q[2] * v[0] - q[0] * v[2]), 2 * (q[0] * v[1] - q[1] * v[0])};
	o[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
	o[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
	o[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
}

static bool mq_normalize (float q[4])
{
	const float length = sqrtf (q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
	if (!(length > 1e-6f) || !isfinite (length)) return false;
	for (int k = 0; k < 4; ++k)
		q[k] /= length;
	return true;
}

static void mq_from_basis (float q[4], const float basis[3][3])
{
	float m[3][3];
	for (int i = 0; i < 3; ++i)
		for (int j = 0; j < 3; ++j)
			m[i][j] = basis[j][i];
	const float trace = m[0][0] + m[1][1] + m[2][2];
	if (trace > 0)
	{
		const float s = sqrtf (trace + 1.0f) * 2;
		q[3] = 0.25f * s;
		q[0] = (m[2][1] - m[1][2]) / s;
		q[1] = (m[0][2] - m[2][0]) / s;
		q[2] = (m[1][0] - m[0][1]) / s;
	}
	else if (m[0][0] > m[1][1] && m[0][0] > m[2][2])
	{
		const float s = sqrtf (1.0f + m[0][0] - m[1][1] - m[2][2]) * 2;
		q[0] = 0.25f * s;
		q[1] = (m[0][1] + m[1][0]) / s;
		q[2] = (m[0][2] + m[2][0]) / s;
		q[3] = (m[2][1] - m[1][2]) / s;
	}
	else if (m[1][1] > m[2][2])
	{
		const float s = sqrtf (1.0f + m[1][1] - m[0][0] - m[2][2]) * 2;
		q[0] = (m[0][1] + m[1][0]) / s;
		q[1] = 0.25f * s;
		q[2] = (m[1][2] + m[2][1]) / s;
		q[3] = (m[0][2] - m[2][0]) / s;
	}
	else
	{
		const float s = sqrtf (1.0f + m[2][2] - m[0][0] - m[1][1]) * 2;
		q[0] = (m[0][2] + m[2][0]) / s;
		q[1] = (m[1][2] + m[2][1]) / s;
		q[2] = 0.25f * s;
		q[3] = (m[1][0] - m[0][1]) / s;
	}
	mq_normalize (q);
}

static void mq_angular_velocity (float out[3], const float prev[4], const float now[4], float dt)
{
	float conj[4], delta[4];
	mq_conj (conj, prev);
	mq_mul (delta, now, conj);
	if (delta[3] < 0)
	{
		delta[0] = -delta[0];
		delta[1] = -delta[1];
		delta[2] = -delta[2];
		delta[3] = -delta[3];
	}
	const float axis_length = sqrtf (delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2]);
	if (!(axis_length > 1e-6f) || !(dt > 0))
	{
		out[0] = out[1] = out[2] = 0;
		return;
	}
	const float angle = 2 * atan2f (axis_length, fabsf (delta[3])) / dt;
	out[0] = delta[0] / axis_length * angle;
	out[1] = delta[1] / axis_length * angle;
	out[2] = delta[2] / axis_length * angle;
}

static phys_particle_t *Joint (mannequin_t *m, int joint)
{
	return &m->ragdoll.particles[joint];
}
static const phys_particle_t *JointC (const mannequin_t *m, int joint)
{
	return &m->ragdoll.particles[joint];
}

/* ---- the root frame and the forward kinematics ---- */

/* The root's frame, read from the pelvis and the two hips, which form a
 * small rigid triangle: up from the hips toward the pelvis, left across the
 * hips, forward at right angles. */
static void Mannequin_RootFrame (const mannequin_t *m, float basis[3][3])
{
	const float *pelvis = JointC (m, MANNEQUIN_PELVIS)->position;
	const float *left_hip = JointC (m, MANNEQUIN_THIGH_L)->position;
	const float *right_hip = JointC (m, MANNEQUIN_THIGH_R)->position;
	float		up[3] = {2 * pelvis[0] - left_hip[0] - right_hip[0], 2 * pelvis[1] - left_hip[1] - right_hip[1], 2 * pelvis[2] - left_hip[2] - right_hip[2]};
	float		left[3] = {left_hip[0] - right_hip[0], left_hip[1] - right_hip[1], left_hip[2] - right_hip[2]};
	float		length = sqrtf (up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
	if (!(length > 1e-6f))
		up[0] = up[1] = 0, up[2] = 1;
	else
		for (int k = 0; k < 3; ++k)
			up[k] /= length;
	float along = left[0] * up[0] + left[1] * up[1] + left[2] * up[2];
	for (int k = 0; k < 3; ++k)
		left[k] -= up[k] * along;
	length = sqrtf (left[0] * left[0] + left[1] * left[1] + left[2] * left[2]);
	if (!(length > 1e-6f))
		left[0] = 1, left[1] = left[2] = 0;
	else
		for (int k = 0; k < 3; ++k)
			left[k] /= length;
	basis[2][0] = up[0];
	basis[2][1] = up[1];
	basis[2][2] = up[2];
	basis[1][0] = left[0];
	basis[1][1] = left[1];
	basis[1][2] = left[2];
	basis[0][0] = left[1] * up[2] - left[2] * up[1];
	basis[0][1] = left[2] * up[0] - left[0] * up[2];
	basis[0][2] = left[0] * up[1] - left[1] * up[0];
}

/* The frame the servo aims in: the world's, so a target pose is in world
 * terms and holding it keeps the body upright. How the pelvis really leans
 * is read separately, and reported in the observation. */
static void Mannequin_ControlFrame (const mannequin_t *m, float basis[3][3])
{
	(void)m;
	basis[0][0] = 1;
	basis[0][1] = basis[0][2] = 0;
	basis[1][0] = basis[1][2] = 0;
	basis[1][1] = 1;
	basis[2][0] = basis[2][1] = 0;
	basis[2][2] = 1;
}

/* The world orientation and place of each joint for the target pose: each
 * joint turned by its target from its parent, and aimed at its actual
 * parent's place. */
static void Mannequin_FK (const mannequin_t *m, float (*pos)[3], float (*rot)[4])
{
	float basis[3][3];
	Mannequin_ControlFrame (m, basis);
	mq_from_basis (rot[0], basis);
	pos[0][0] = JointC (m, MANNEQUIN_PELVIS)->position[0];
	pos[0][1] = JointC (m, MANNEQUIN_PELVIS)->position[1];
	pos[0][2] = JointC (m, MANNEQUIN_PELVIS)->position[2];
	for (int j = 1; j < MANNEQUIN_JOINTS; ++j)
	{
		const int	parent = g_joints[j].parent;
		float		offset[3];
		mq_mul (rot[j], rot[parent], m->target[j]);
		mq_rotate (offset, rot[j], g_joints[j].offset);
		for (int axis = 0; axis < 3; ++axis)
			pos[j][axis] = JointC (m, parent)->position[axis] + offset[axis];
	}
}

void Mannequin_Init (mannequin_t *m, const float root[3], float yaw)
{
	if (!m) return;
	memset (m, 0, sizeof (*m));
	Phys_DefaultSettings (&m->settings);
	m->settings.step = 1.0f / 120.0f;
	m->settings.most_steps = 16;
	m->servo = 10000.0f;
	for (int axis = 0; axis < 3; ++axis)
		m->root[axis] = m->home[axis] = root ? root[axis] : 0;
	m->home_yaw = yaw;
	mq_from_yaw (m->root_q, yaw);
	for (int j = 0; j < MANNEQUIN_JOINTS; ++j)
		mq_identity (m->target[j]);

	/* The bind pose, in the root's own frame. */
	float	bind[MANNEQUIN_JOINTS][12];
	int16_t parents[MANNEQUIN_JOINTS];
	uint8_t skinned[MANNEQUIN_JOINTS], kinds[MANNEQUIN_JOINTS];
	for (int j = 0; j < MANNEQUIN_JOINTS; ++j)
	{
		parents[j] = (int16_t)g_joints[j].parent;
		skinned[j] = 1;
		kinds[j] = RAGDOLL_JOINT_UNKNOWN;
	}
	kinds[MANNEQUIN_NECK] = RAGDOLL_JOINT_STIFF;
	kinds[MANNEQUIN_FOREARM_L] = kinds[MANNEQUIN_FOREARM_R] = RAGDOLL_JOINT_HINGE;
	kinds[MANNEQUIN_SHIN_L] = kinds[MANNEQUIN_SHIN_R] = RAGDOLL_JOINT_HINGE;

	float local[MANNEQUIN_JOINTS][3];
	for (int j = 0; j < MANNEQUIN_JOINTS; ++j)
	{
		const int parent = g_joints[j].parent;
		for (int axis = 0; axis < 3; ++axis)
			local[j][axis] = g_joints[j].offset[axis] + (parent >= 0 ? local[parent][axis] : 0);
		memset (bind[j], 0, sizeof (bind[j]));
		bind[j][0] = bind[j][5] = bind[j][10] = 1;
		bind[j][3] = local[j][0];
		bind[j][7] = local[j][1];
		bind[j][11] = local[j][2];
	}

	const ragdoll_skeleton_t skeleton = {MANNEQUIN_JOINTS, parents, (const float (*)[12])bind, skinned, kinds};
	if (!Ragdoll_BuildRig (&m->rig, &skeleton))
		return;

	float yawq[4], pose[MANNEQUIN_JOINTS][12];
	mq_from_yaw (yawq, yaw);
	for (int j = 0; j < MANNEQUIN_JOINTS; ++j)
	{
		float offset[3];
		mq_rotate (offset, yawq, local[j]);
		memcpy (pose[j], bind[j], sizeof (pose[j]));
		pose[j][3] = m->root[0] + offset[0];
		pose[j][7] = m->root[1] + offset[1];
		pose[j][11] = m->root[2] + offset[2];
		m->place[j][0] = pose[j][3];
		m->place[j][1] = pose[j][7];
		m->place[j][2] = pose[j][11];
		mq_identity (m->rotation[j]);
	}
	Ragdoll_Start (&m->ragdoll, &m->rig, (const float (*)[12])pose, NULL, 2.0f);
}

void Mannequin_Reset (mannequin_t *m)
{
	if (!m) return;
	const float home[3] = {m->home[0], m->home[1], m->home[2]};
	const float yaw = m->home_yaw;
	Mannequin_Init (m, home, yaw);
}

bool Mannequin_SetAction (mannequin_t *m, const float *action)
{
	if (!m || !action) return false;
	float quats[MANNEQUIN_JOINTS][4];
	for (int j = 0; j < MANNEQUIN_JOINTS; ++j)
	{
		for (int k = 0; k < 4; ++k)
			quats[j][k] = action[MANNEQUIN_ACT_JOINT (j) + k];
		if (!mq_normalize (quats[j])) return false;
	}
	memcpy (m->target, quats, sizeof (quats));
	return true;
}

int Mannequin_Step (mannequin_t *m, float dt, phys_trace_fn trace, void *user)
{
	if (!m || !(dt > 0) || !isfinite (dt)) return 0;
	Phys_Wake (&m->ragdoll.body);
	/* The servo: a spring and a dashpot on each bone turn it toward its
	 * target, the pull on the joint and the push back on its parent equal, so
	 * straightening a leg against the floor lifts the body as a joint does. */
	float basis[3][3], root_q[4], pos[MANNEQUIN_JOINTS][3], rot[MANNEQUIN_JOINTS][4];
	Mannequin_RootFrame (m, basis);
	mq_from_basis (root_q, basis);
	Mannequin_FK (m, pos, rot);
	memcpy (m->rotation, rot, sizeof (rot));
	const float damping = m->servo * 0.06f;
	for (int j = 1; j < MANNEQUIN_JOINTS; ++j)
	{
		const int		 parent = g_joints[j].parent;
		phys_particle_t *jp = Joint (m, j), *pp = Joint (m, parent);
		for (int axis = 0; axis < 3; ++axis)
		{
			const float error = pos[j][axis] - jp->position[axis];
			const float relative = jp->velocity[axis] - pp->velocity[axis];
			const float change = (m->servo * error * dt - damping * relative * dt) / (1.0f + damping * dt);
			jp->velocity[axis] += change * 0.5f;
			pp->velocity[axis] -= change * 0.5f;
		}
	}
	const int steps = Phys_Advance (&m->ragdoll.body, &m->settings, dt, trace, user);
	for (int j = 0; j < MANNEQUIN_JOINTS; ++j)
		for (int axis = 0; axis < 3; ++axis)
			m->place[j][axis] = JointC (m, j)->position[axis];
	float after[4];
	Mannequin_RootFrame (m, basis);
	mq_from_basis (after, basis);
	mq_angular_velocity (m->root_angvel, root_q, after, dt);
	memcpy (m->root_q, after, sizeof (after));
	for (int axis = 0; axis < 3; ++axis)
	{
		m->root[axis] = JointC (m, MANNEQUIN_PELVIS)->position[axis];
		m->root_vel[axis] = JointC (m, MANNEQUIN_PELVIS)->velocity[axis];
	}
	return steps;
}

void Mannequin_Observe (const mannequin_t *m, float *obs)
{
	if (!m || !obs) return;
	const float *root = JointC (m, MANNEQUIN_PELVIS)->position;
	obs[MANNEQUIN_OBS_ROOT + 0] = root[0];
	obs[MANNEQUIN_OBS_ROOT + 1] = root[1];
	obs[MANNEQUIN_OBS_ROOT + 2] = root[2];
	for (int k = 0; k < 4; ++k)
		obs[MANNEQUIN_OBS_ROOTQ + k] = m->root_q[k];
	for (int axis = 0; axis < 3; ++axis)
	{
		obs[MANNEQUIN_OBS_ROOTVEL + axis] = JointC (m, MANNEQUIN_PELVIS)->velocity[axis];
		obs[MANNEQUIN_OBS_ROOTANGVEL + axis] = m->root_angvel[axis];
	}
	for (int j = 0; j < MANNEQUIN_JOINTS; ++j)
		for (int axis = 0; axis < 3; ++axis)
		{
			obs[MANNEQUIN_OBS_JOINTPOS (j) + axis] = JointC (m, j)->position[axis] - root[axis];
			obs[MANNEQUIN_OBS_JOINTVEL (j) + axis] = JointC (m, j)->velocity[axis];
		}
	const int ends[4] = {MANNEQUIN_HAND_L, MANNEQUIN_HAND_R, MANNEQUIN_FOOT_L, MANNEQUIN_FOOT_R};
	for (int e = 0; e < 4; ++e)
		for (int axis = 0; axis < 3; ++axis)
			obs[MANNEQUIN_OBS_EE + e * 3 + axis] = JointC (m, ends[e])->position[axis] - root[axis];
}

void Mannequin_JointPlace (const mannequin_t *m, int joint, float out[3])
{
	if (!m || !out || joint < 0 || joint >= MANNEQUIN_JOINTS) return;
	for (int axis = 0; axis < 3; ++axis)
		out[axis] = JointC (m, joint)->position[axis];
}

float Mannequin_WorstLink (const mannequin_t *m)
{
	return m ? Phys_WorstLink (&m->ragdoll.body) : 0;
}
