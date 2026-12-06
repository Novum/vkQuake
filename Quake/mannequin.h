/* A mannequin: a little humanoid built on the ragdoll solver, for testing a
 * physics-based character controller. No engine dependencies.
 *
 * The mannequin is seventeen joints, one particle each, held together by the
 * ragdoll rig built from the same skeleton: knees and elbows that bend one
 * way, a spine that turns only so far, and bones that do not pass through
 * each other. The pelvis is a free particle: gravity and the floor move it,
 * and the legs hold it up. The controller only sets the joints; the root
 * goes where the physics and the feet take it, as in the SMP paper.
 *
 * A servo turns each bone toward a target local rotation: a spring pulls the
 * joint toward its target place and a dashpot keeps it from ringing. The
 * target is one quaternion a joint, the identity being the bind pose. The
 * servo aims in the world's frame, so a target pose is in world terms and
 * holding it keeps the body upright. The root's orientation is read from the
 * pelvis and the two thighs; a full rigid-body root with its own rotational
 * inertia is a later refinement.
 *
 * Quaternions are (x, y, z, w), and rotate a vector the way an engine
 * ordinarily does: v' = q v q^-1.
 *
 * The observation is a flat vector: the root's place, orientation and
 * velocity, then for each joint its place in the root's frame and its
 * velocity, then the places of the two hands and the two feet in the root's
 * frame.
 */
#ifndef QUIVER_MANNEQUIN_H
#define QUIVER_MANNEQUIN_H
#include <stdbool.h>
#include <stdint.h>
#include "phys_body.h"
#include "phys_ragdoll.h"

#define MANNEQUIN_JOINTS 17

/* The action: one quaternion (4) for each joint, in the joint's own frame. */
#define MANNEQUIN_ACT_JOINT(j) ((j)*4)
#define MANNEQUIN_ACT_DIM (MANNEQUIN_JOINTS * 4)

/* The observation: the root's place (3), orientation (4) and velocity (3
 * linear, 3 angular), then each joint's place in the root's frame (3) and
 * velocity (3), then the two hands and the two feet in the root's frame. */
#define MANNEQUIN_OBS_ROOT 0
#define MANNEQUIN_OBS_ROOTQ 3
#define MANNEQUIN_OBS_ROOTVEL 7
#define MANNEQUIN_OBS_ROOTANGVEL 10
#define MANNEQUIN_OBS_JOINTPOS(j) (13 + (j)*3)
#define MANNEQUIN_OBS_JOINTVEL(j) (13 + MANNEQUIN_JOINTS * 3 + (j)*3)
#define MANNEQUIN_OBS_EE (13 + MANNEQUIN_JOINTS * 6)
#define MANNEQUIN_OBS_DIM (MANNEQUIN_OBS_EE + 4 * 3)

/* The named joints, so a caller can read a hand or a foot. */
enum
{
	MANNEQUIN_PELVIS = 0,
	MANNEQUIN_SPINE,
	MANNEQUIN_CHEST,
	MANNEQUIN_NECK,
	MANNEQUIN_HEAD,
	MANNEQUIN_UPPERARM_L,
	MANNEQUIN_FOREARM_L,
	MANNEQUIN_HAND_L,
	MANNEQUIN_UPPERARM_R,
	MANNEQUIN_FOREARM_R,
	MANNEQUIN_HAND_R,
	MANNEQUIN_THIGH_L,
	MANNEQUIN_SHIN_L,
	MANNEQUIN_FOOT_L,
	MANNEQUIN_THIGH_R,
	MANNEQUIN_SHIN_R,
	MANNEQUIN_FOOT_R
};

typedef struct
{
	const char *name;
	int			parent;	 /* -1 for the root */
	float		offset[3]; /* where the joint is, in its parent's frame, in the bind pose */
} mannequin_jointdef_t;

/* The bind pose, shared by every mannequin. */
const mannequin_jointdef_t *Mannequin_Definition (void);

typedef struct
{
	/* The body: a ragdoll rig made of this skeleton, with the joints a real
	 * body has — knees and elbows that bend one way, a spine that turns only
	 * so far, and bones that do not pass through each other. */
	ragdoll_rig_t	rig;
	ragdoll_t		ragdoll;
	phys_settings_t settings;

	/* Target local rotations, one quaternion a joint; the identity is the
	 * bind pose. */
	float target[MANNEQUIN_JOINTS][4];

	/* The root, read from the body: its place, orientation and velocity. */
	float root[3];
	float root_q[4];
	float root_vel[3];
	float root_angvel[3];

	/* The world orientation and place of each joint, as set by the servo's
	 * forward kinematics; read back for drawing. */
	float rotation[MANNEQUIN_JOINTS][4];
	float place[MANNEQUIN_JOINTS][3];

	/* Where it began, for Reset. */
	float home[3];
	float home_yaw;

	/* The spring that turns each bone toward its target, in shares of the way
	 * a second squared; a dashpot a small share of it keeps it from ringing.
	 * 10000 is a good value. */
	float servo;
} mannequin_t;

/* Begins a mannequin standing: the root at `root`, facing `yaw`, every joint
 * at its bind pose and still. */
void Mannequin_Init (mannequin_t *m, const float root[3], float yaw);
/* Back to the bind pose, upright at `home`. */
void Mannequin_Reset (mannequin_t *m);
/* Copies a target pose in: one quaternion a joint. Out-of-range and
 * quaternions of no length are refused. */
bool Mannequin_SetAction (mannequin_t *m, const float *action);
/* Moves the mannequin on by `dt` seconds toward its target pose, in whole
 * solver steps, and returns how many. `trace` stops the particles at the
 * world; it may be NULL for a mannequin in the void. */
int Mannequin_Step (mannequin_t *m, float dt, phys_trace_fn trace, void *user);
/* Fills `obs` (MANNEQUIN_OBS_DIM floats) with what a policy sees. */
void Mannequin_Observe (const mannequin_t *m, float *obs);
/* A joint's place in the world, as it is after the last step. */
void Mannequin_JointPlace (const mannequin_t *m, int joint, float out[3]);
/* The worst any link is from its length: how torn the body is. */
float Mannequin_WorstLink (const mannequin_t *m);
#endif
