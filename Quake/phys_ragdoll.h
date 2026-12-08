/* A ragdoll from a model's skeleton. No engine dependencies.
 *
 * A rig is made once for a skeleton: which joints are simulated, each as a
 * particle, and the links that hold them. A ragdoll is one body on that rig,
 * started from a pose of the skeleton and stepped by the solver; its
 * particles are turned back into a transform for every joint, to skin the
 * model with.
 *
 * Joints that carry no part of the mesh and have none above them, a model's
 * "root" and the like, are not simulated: they are carried by the joint they
 * hang from. A bone is a rod. A joint and the one two above it are kept
 * between bent and straight, which is how far a limb folds, and nearly
 * straight along the trunk. Joints that hang from the same one are rodded
 * together, which makes a pelvis and a chest that keep their shape.
 *
 * The middle joints of a limb are hinges: a knee or an elbow bends in the
 * plane it is bent in in the bind pose, and no further back than straight.
 * A joint is taken for one if it is said to be, or, when nothing is said of
 * it, if it is drawn a little bent. The first joint of a limb, a hip or a
 * shoulder, turns any way.
 *
 * A chest turns only so far about the spine against the pelvis: without
 * that a body lying down is as often as not wrung right round, its chest
 * face down and its hips face up.
 *
 * A joint said to be stiff, a neck or a collarbone, bends only a little: the
 * joint below it is held to the joint above it and to those beside it, with
 * some give. Left a ball joint, a head lies folded back on its chest and a
 * shoulder up by its ear.
 *
 * The body is kept out of itself: its bones, as thick as they are said to
 * be, do not pass through each other, but for those that lie nearer than
 * that in the bind pose, a collarbone and the spine it is by.
 * A part of the skeleton that hangs from nothing simulated, a weapon say, is
 * rodded to whatever was nearest it in the pose the ragdoll began from.
 *
 * Transforms are three rows of four: a rotation and, in the last column, a
 * place, as the engine keeps a joint's.
 */
#ifndef QUIVER_PHYS_RAGDOLL_H
#define QUIVER_PHYS_RAGDOLL_H
#include "phys_body.h"

#define RAGDOLL_MOST_JOINTS PHYS_MOST_PARTICLES
#define RAGDOLL_MOST_LINKS	320
#define RAGDOLL_MOST_HINGES PHYS_MOST_HINGES
#define RAGDOLL_MOST_TWISTS PHYS_MOST_TWISTS

/* What a joint is said to be by whoever knows the skeleton, from what its
 * joints are called, say. */
#define RAGDOLL_JOINT_UNKNOWN 0 /* a hinge if it is drawn like one */
#define RAGDOLL_JOINT_HINGE	  1 /* a knee, an elbow */
#define RAGDOLL_JOINT_BALL	  2 /* a shoulder, a tail: it turns any way */
#define RAGDOLL_JOINT_STIFF	  3 /* a neck, a collarbone: the joint below it stays about where it is against the chest */

typedef struct
{
	uint32_t joint_count;
	const int16_t *parents;	   /* a joint's parent comes before it; -1 for none */
	const float	  (*bind)[12]; /* each joint in the pose the mesh was made in, in the model's space */
	const uint8_t *skinned;	   /* nonzero for a joint that some of the mesh is weighted to */
	const uint8_t *kinds;	   /* RAGDOLL_JOINT_ for each joint, or NULL for nothing known of any */
} ragdoll_skeleton_t;

typedef struct
{
	uint32_t joint_count, particle_count, link_count;
	int16_t	 particle_of[RAGDOLL_MOST_JOINTS]; /* a joint's particle, or -1 if it is carried */
	int16_t	 joint_of[RAGDOLL_MOST_JOINTS];	   /* a particle's joint */
	/* For a simulated joint, the simulated joint it hangs from, or -1. For a
	 * carried joint, the simulated joint that carries it. */
	int16_t rig_parent[RAGDOLL_MOST_JOINTS];
	/* The one or two simulated joints below it that its turn is read from, or -1. */
	int16_t aim[RAGDOLL_MOST_JOINTS][2];
	/* Nonzero for a joint in a part of the skeleton that hangs from nothing simulated. */
	uint8_t		loose[RAGDOLL_MOST_JOINTS];
	/* Nonzero for a joint of the trunk: a pelvis, a spine, a chest. */
	uint8_t trunk[RAGDOLL_MOST_JOINTS];
	/* Nonzero for a simulated joint whose bone is long enough to say how the
	 * joint above it is turned: not a stub, the place a muzzle's flame is drawn. */
	uint8_t tells[RAGDOLL_MOST_JOINTS];
	int16_t		root; /* the joint the rest of the body hangs from */
	float		reach; /* the furthest any joint is from the root in the bind pose */
	phys_link_t links[RAGDOLL_MOST_LINKS];
	/* The hinges, each with its axis in the bind pose; and for a joint, the
	 * hinge at the joint below it, or -1: the hinge says how that bone is
	 * turned about itself. */
	uint32_t	 hinge_count;
	phys_hinge_t hinges[RAGDOLL_MOST_HINGES];
	float		 hinge_axis[RAGDOLL_MOST_HINGES][3];
	int16_t		 hinge_below[RAGDOLL_MOST_JOINTS];
	/* How far each part of the trunk may turn about the spine against the
	 * part below it: a chest against a pelvis. */
	uint32_t	 twist_count;
	phys_twist_t twists[RAGDOLL_MOST_TWISTS];
	/* The bones that are kept out of each other: each simulated joint of
	 * the body and the one it hangs from, as particles. */
	uint32_t bone_count;
	uint16_t bones[RAGDOLL_MOST_JOINTS][2];
	/* The skeleton's bind pose, so that a rig needs nothing else once it is
	 * made: a model may be loaded again under a body that is still lying there. */
	float bind[RAGDOLL_MOST_JOINTS][12];
} ragdoll_rig_t;

/* False for a skeleton nothing can be made of: none, too many joints, a
 * parent after its child, or no joint that carries any of the mesh. */
bool Ragdoll_BuildRig (ragdoll_rig_t *rig, const ragdoll_skeleton_t *skeleton);

typedef struct
{
	phys_body_t		body;
	phys_particle_t particles[RAGDOLL_MOST_JOINTS];
	phys_link_t		links[RAGDOLL_MOST_LINKS];
	phys_hinge_t	hinges[RAGDOLL_MOST_HINGES];
	phys_bone_t		bones[PHYS_MOST_BONES];
	phys_twist_t	twists[RAGDOLL_MOST_TWISTS];
} ragdoll_t;

/* Begins a ragdoll in a pose: each joint's transform in the world. Every
 * particle sets off at `velocity`. `radius` is how thick its bones are. */
bool Ragdoll_Start (ragdoll_t *ragdoll, const ragdoll_rig_t *rig, const float (*pose)[12], const float velocity[3], float radius);
/* Throws the body: every particle gains `velocity`, those higher up more of
 * it, up to (1 + topple) times as much at the top, so that it goes over. */
void Ragdoll_Shove (ragdoll_t *ragdoll, const float velocity[3], float topple);
/* Each joint's transform in the world as the body is now: joint_count of them. */
void Ragdoll_Pose (const ragdoll_t *ragdoll, const ragdoll_rig_t *rig, float (*pose)[12]);
/* The body's middle and how far from it any particle is. */
void Ragdoll_Bounds (const ragdoll_t *ragdoll, float middle[3], float *radius);
#endif
