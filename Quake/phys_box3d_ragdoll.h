/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A ragdoll of rigid bodies by Box3D, from a rig of phys_ragdoll.h. No
 * engine dependencies. See docs/physics.md.
 *
 * Each joint whose bone is long enough to be a part of its own is a rigid
 * body, turned as the joint is turned: a joint's transform is its body's.
 * The body is the capsules of the bones that hang from the joint, as thick as
 * the ragdoll is said to be and a quarter more along the trunk; a hand or a
 * foot, a joint with nothing below it, is a ball. A joint too near the one
 * above it to be a part of its own, the place a muzzle's flame is drawn at, is
 * carried by that one, and so is a joint nothing of the mesh is on. A loose
 * part of the skeleton, one that hangs from nothing simulated, a gun a hand
 * held, is a ball on the part nearest it as it begins, and stays there.
 *
 * Bodies are held at their joints. A knee or an elbow, as the rig has the
 * hinges, is a hinge that bends from straight, and a little past, to folded.
 * Every other joint turns any way within a cone about how its bone lies in
 * the bind pose, and turns about that bone only so far: a spine a little at
 * each joint, a neck and a collarbone a little, a hip more, a shoulder most.
 * Each joint has some friction, so that a body comes to rest and does not
 * flop for ever; none while it is past its limit (PhysB3_RagdollSettle).
 *
 * A body's parts collide with each other, but for those that are joined and
 * those whose shapes lie against each other in the bind pose: a thigh and the
 * other thigh, a neck and a shoulder. They collide with the map, movers,
 * props and other ragdolls, not with the boxes of players and monsters.
 *
 * Poses are transforms of three rows of four, as phys_ragdoll.h has them, in
 * Quake's units. */
#ifndef QUIVER_PHYS_BOX3D_RAGDOLL_H
#define QUIVER_PHYS_BOX3D_RAGDOLL_H
#include "phys_box3d.h"
#include "phys_ragdoll.h"

typedef struct physb3_ragdoll_s physb3_ragdoll_t;

/* Begins a ragdoll in `pose`, each joint's transform in the world, every
 * part of it going at `velocity`. `kinds` is what each joint is said to be
 * (RAGDOLL_JOINT_), or NULL; `radius` how thick its limbs are, in units;
 * `weight` how heavy all of it is, in kilograms, or 0 for as heavy as water.
 * NULL if no body can be made. */
physb3_ragdoll_t *PhysB3_AddRagdoll (physb3_t *world, const ragdoll_rig_t *rig, const uint8_t *kinds, const float (*pose)[12], const float velocity[3],
	float radius, float weight);
/* How heavy a body of a skeleton that reaches `reach` units from its root
 * is: a man, 27 units from his hips to his furthest, 70 kilograms. */
float PhysB3_RagdollWeight (float reach);
/* Takes its bodies out of the world, if there is one still, and frees it. */
void PhysB3_RemoveRagdoll (physb3_t *world, physb3_ragdoll_t *ragdoll);

/* Every part gains `velocity`, those higher up more of it, up to (1 + topple)
 * times as much at the top, so that it goes over. */
void PhysB3_ShoveRagdoll (physb3_t *world, physb3_ragdoll_t *ragdoll, const float velocity[3], float topple);
/* Before each step of the world while it is awake: a joint past its limit is
 * let go of by its friction, which would hold it there, until it is back. */
void PhysB3_RagdollSettle (physb3_t *world, physb3_ragdoll_t *ragdoll);
/* Each joint's transform in the world as the body is now: as many as the rig has joints. */
void PhysB3_RagdollPose (const physb3_t *world, const physb3_ragdoll_t *ragdoll, float (*pose)[12]);
/* Where the root of it is, and the box all of it is in, in the world. */
void PhysB3_RagdollBounds (const physb3_t *world, const physb3_ragdoll_t *ragdoll, float root[3], float mins[3], float maxs[3]);
/* False once every part of it is asleep. */
bool PhysB3_RagdollAwake (const physb3_t *world, const physb3_ragdoll_t *ragdoll);
void PhysB3_WakeRagdoll (physb3_t *world, physb3_ragdoll_t *ragdoll);
/* How fast its fastest part goes, in units a second. */
float PhysB3_RagdollFastest (const physb3_t *world, const physb3_ragdoll_t *ragdoll);

typedef struct
{
	int	  bodies, hinges, balls, apart; /* apart: pairs of parts kept from colliding */
	float mass;						  /* kilograms */
	/* The worst a joint is out of place, in units, and past its limit, in
	 * degrees; and the joint of the rig that is furthest past it, or -1. */
	float worst_gap, worst_limit;
	int	  worst_joint;
} physb3_ragdoll_stats_t;
void PhysB3_RagdollStats (const physb3_t *world, const physb3_ragdoll_t *ragdoll, physb3_ragdoll_stats_t *stats);
#endif
