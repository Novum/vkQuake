/* A humanoid built on the articulated rigid-body solver: a free pelvis and a
 * tree of revolute, spherical and welded links with real masses and inertias.
 * No engine dependencies. This is the forward-dynamics body a physics
 * character policy controls: it takes joint targets and balances itself on
 * its feet against gravity.
 *
 * X is forward, Y left, Z up, as the engine has them. The pelvis is the free
 * root. The spine, neck, shoulders and hips are spherical joints; the elbows
 * and knees are revolute; the feet are welded to the shins. The feet carry
 * collision spheres so the body stands on the ground, and the torso, head and
 * limbs carry spheres so a fall does not tunnel.
 *
 * The reference (bind) pose is upright with the arms out to the sides, the
 * knees a little bent. The caller sets joint targets; a proportional-
 * derivative controller in the solver drives each joint toward them.
 */
#ifndef QUIVER_ARTICULATED_HUMANOID_H
#define QUIVER_ARTICULATED_HUMANOID_H
#include "articulated.h"

/* The links, by name. */
enum
{
	HUMAN_PELVIS = 0,
	HUMAN_TORSO,
	HUMAN_HEAD,
	HUMAN_UPPERARM_L,
	HUMAN_FOREARM_L,
	HUMAN_UPPERARM_R,
	HUMAN_FOREARM_R,
	HUMAN_THIGH_L,
	HUMAN_SHIN_L,
	HUMAN_FOOT_L,
	HUMAN_THIGH_R,
	HUMAN_SHIN_R,
	HUMAN_FOOT_R,
	HUMAN_LINKS
};

/* The controllable joint freedoms: six spherical joints (spine, neck, two
 * shoulders, two hips) at three each, and four revolute joints (two elbows,
 * two knees) at one each. The root's six freedoms are the pelvis's own. */
#define HUMAN_JOINT_DOF 22

/* The action: one target for each controllable joint in link order, a
 * rotation vector (axis * angle, 3) for a spherical joint and an angle (1)
 * for a revolute joint. */
#define HUMAN_ACT_DIM HUMAN_JOINT_DOF

/* The observation: the root's place (3), orientation (4), linear and angular
 * velocity (6), each joint's position and velocity (HUMAN_JOINT_DOF each),
 * then the two feet, two hands and the head relative to the root (15). */
#define HUMAN_OBS_ROOT 0
#define HUMAN_OBS_ROOTQ 3
#define HUMAN_OBS_ROOTVEL 7
#define HUMAN_OBS_ROOTANGVEL 10
#define HUMAN_OBS_JOINTPOS 13
#define HUMAN_OBS_JOINTVEL (HUMAN_OBS_JOINTPOS + HUMAN_JOINT_DOF)
#define HUMAN_OBS_EE (HUMAN_OBS_JOINTVEL + HUMAN_JOINT_DOF)
#define HUMAN_OBS_DIM (HUMAN_OBS_EE + 5 * 3)

typedef struct
{
	art_body_t body;
	float	   home[3];
	float	   home_yaw;
} humanoid_t;

/* Begins a humanoid standing at `root` (the pelvis), facing `yaw`, every
 * joint at its bind pose and still. */
void Humanoid_Init (humanoid_t *h, const float root[3], float yaw);
/* The link definitions (parents, joints), shared by every humanoid. */
const art_linkdef_t *Humanoid_Definition (void);
/* Back to the bind pose, upright at `home`. */
void Humanoid_Reset (humanoid_t *h);
/* Moves the humanoid on by `dt` seconds. */
void Humanoid_Step (humanoid_t *h, float dt);
/* Sets the target of a revolute joint (elbow, knee), in radians. */
void Humanoid_SetTargetAngle (humanoid_t *h, int link, float angle);
/* Sets the target orientation of a spherical joint (spine, neck, shoulder,
 * hip), as a quaternion (x, y, z, w). */
void Humanoid_SetTargetQuat (humanoid_t *h, int link, const float q[4]);
/* Sets every joint target from a flat action (HUMAN_ACT_DIM floats). */
void Humanoid_SetActions (humanoid_t *h, const float *action);
/* Fills `obs` (HUMAN_OBS_DIM floats) with what a policy sees. */
void Humanoid_Observe (const humanoid_t *h, float *obs);
/* A link's place and orientation in the world, for drawing. */
void Humanoid_LinkTransform (const humanoid_t *h, int link, float pos[3], float quat[4]);
#endif
