/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What a player's grab does to a body, by the type of its PhysicsJoint: the
 * pure part of sv_grab.c, with no engine dependency. A revolute joint takes
 * a torque about its axis (the look pulling at the held point, times the
 * lever from the axis), a prismatic one a force along its axis (the part of
 * the look's pull that is along it), and a fixed one nothing: it is a solid
 * prop that can be taken hold of and does not give. Vectors are in the
 * world, in Quake units; the strength is the player's force in newtons. */
#ifndef QUIVER_SV_GRAB_JOINT_H
#define QUIVER_SV_GRAB_JOINT_H

#include "editor_node.h"

typedef enum
{
	SV_GRAB_NOTHING, /* held, applies nothing */
	SV_GRAB_TORQUE,	 /* the amount is a torque about the axis, newton units */
	SV_GRAB_FORCE,	 /* the amount is a force along the axis, newtons */
} sv_grab_apply_t;

/* What a joint of this type takes. */
sv_grab_apply_t SvGrabJoint_Applies (editor_joint_type_t type);

/* The amount (signed, along the unit `axis`) a pull of `strain` (0..1) of
 * `strength` newtons in the unit direction `pull` makes on a joint of
 * `type` at `pivot`, when `held` is where the player has hold of it. Gives
 * what kind of amount it is in `*applies`, and, if not NULL, the lever
 * (distance from the axis to `held`) in `*lever`. Zero for a fixed joint,
 * and for a revolute joint held on its axis (under a unit), where there is
 * no purchase. */
float SvGrabJoint_Amount (editor_joint_type_t type, const float pivot[3], const float axis[3], const float held[3], const float pull[3], float strain,
	float strength, sv_grab_apply_t *applies, float *lever);

/* The vector to apply to the body for an amount: a torque in newton metres
 * (the amount is newton units, divided by units_per_metre) about the axis, or
 * a force in newtons along it; zero for nothing. */
void SvGrabJoint_Vector (sv_grab_apply_t applies, const float axis[3], float amount, float units_per_metre, float out[3]);

#endif
