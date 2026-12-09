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

/* How fast a body turns, in radians a second about each world axis. */
void PhysB3_AngularVelocity (const physb3_t *world, physb3_body_t body, float velocity[3]);

#endif
