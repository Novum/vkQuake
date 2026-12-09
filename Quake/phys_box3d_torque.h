/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Turning loose bodies: torque, hinged bodies and how fast they turn. Box3D
 * types stay inside phys_box3d.c; these are in Quake's units except where
 * said. Implemented in phys_box3d.c. */
#ifndef QUIVER_PHYS_BOX3D_TORQUE_H
#define QUIVER_PHYS_BOX3D_TORQUE_H

#include "phys_box3d.h"

/* Apply a world-space torque to a loose body for the next step, waking it.
 * The torque is in newton metres (N m), as Box3D has it: a force in newtons
 * times a lever in metres. A lever measured in Quake units is divided by
 * PHYSB3_UNITS_PER_METRE (32) first. Returns false if the body is not a loose
 * body of this world. */
bool PhysB3_ApplyTorque (physb3_t *world, physb3_body_t body, const float torque[3]);

/* A loose box from `mins` to `maxs` about `origin` (units), turned by
 * `angles` (NULL is none), that weighs `mass` kilograms. angular_damping is
 * Box3D's, per second; 0 is none. -1 if it cannot be made. */
physb3_body_t PhysB3_AddLooseBox (physb3_t *world, const float mins[3], const float maxs[3], const float origin[3], const float angles[3], float mass,
	float angular_damping);

/* Holds a loose body to the world by a revolute joint at `pivot` (units, in
 * the world) turning about `axis` (in the world, need not be unit length).
 * With enable_limit it turns only from lower_deg to upper_deg away from
 * where it is now, at most 178 degrees either way. The still body it is held
 * to is the body's own, removed with it. One hinge a body; false if it has
 * one, is not loose, or the axis is zero. */
bool PhysB3_CreateHinge (physb3_t *world, physb3_body_t body, const float pivot[3], const float axis[3], float lower_deg, float upper_deg, bool enable_limit);

/* Holds a loose body to the world by a prismatic joint: it slides along
 * `axis` (in the world) through `pivot` and nowhere else, and does not turn.
 * With enable_limit it slides only from `lower` to `upper` UNITS (Quake
 * units, not degrees) away from where it is now. Same refusals as
 * PhysB3_CreateHinge. */
bool PhysB3_CreateSlider (physb3_t *world, physb3_body_t body, const float pivot[3], const float axis[3], float lower, float upper, bool enable_limit);

/* Holds a loose body rigidly where it is, welded to the world at `pivot`
 * (units). Same refusals as PhysB3_CreateHinge, but for the axis. */
bool PhysB3_CreateWeld (physb3_t *world, physb3_body_t body, const float pivot[3]);

/* How fast a loose body's linear speed dies away by itself, per second: a
 * slider that is not damped coasts until it meets its limit. */
bool PhysB3_SetLinearDamping (physb3_t *world, physb3_body_t body, float damping);

/* Apply a world-space force to a loose body's centre for the next step,
 * waking it. The force is in newtons, as Box3D has it: a direction is the
 * same in either unit, so a caller with a force along a unit axis has
 * nothing to convert; a force given in newton-units (a torque's lever is) is
 * divided by PHYSB3_UNITS_PER_METRE only where a length is in it. False if
 * the body is not a loose body of this world. */
bool PhysB3_ApplyForce (physb3_t *world, physb3_body_t body, const float force[3]);

/* How fast a body turns, in radians a second about each world axis. */
void PhysB3_AngularVelocity (const physb3_t *world, physb3_body_t body, float velocity[3]);

/* How far a limited hinge or slider can still travel. A hinge: radians toward
 * a smaller angle (`below`) and a larger one (`above`). A slider: the same,
 * in Quake units. False if the body has no limited revolute or prismatic
 * joint: a weld, and a joint whose limits are off, are not at a limit. */
bool PhysB3_JointRoom (const physb3_t *world, physb3_body_t body, float *below, float *above);

#endif
