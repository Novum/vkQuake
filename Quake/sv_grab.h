/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Player grab of jointed bodies (doors, sliders, props). See sv_grab.c. */

#ifndef SV_GRAB_H
#define SV_GRAB_H

#include "phys_box3d.h"
#include "sv_grab_joint.h"

/* What the player is currently holding. One at a time. */
typedef struct
{
	physb3_body_t body;         /* the Box3D body, or -1 */
	int           entity;       /* the entity it moves */
	editor_joint_type_t joint;  /* what the body is held by: decides what the grab applies */
	vec3_t        joint_axis;   /* unit axis of the joint (turns about it, slides along it), in world space */
	vec3_t        joint_point;  /* the pivot: a point on the axis, in world space */
	vec3_t        grab_point;   /* where the ray hit, in the body's local frame */
	float         lever_arm;    /* a revolute joint's: distance from the axis to the grab point, in units */
	sv_grab_apply_t applies;    /* what `amount` is: a torque, a force, or nothing */
	float         amount;       /* signed, along joint_axis, to apply this frame: N units for a torque, N for a force */
	qboolean      active;
} sv_grab_t;

/* Called once per server frame before the Box3D step. vieworg is the eye,
 * viewangles the player's v_angle. mouse_delta is how far the look moved
 * since the last frame, in degrees: x to the right, y down.
 * Returns the strain (0 = effortless, 1 = at the strength limit). */
float SV_Grab_Update (const usercmd_t *cmd, const vec3_t vieworg, const vec3_t viewangles,
                      const vec2_t mouse_delta, float frametime);

/* Apply what SV_Grab_Update computed: a torque about the joint's axis for a
 * revolute joint, a force along it for a prismatic one, nothing for a fixed
 * one. Call after the grab has been updated and before or inside the Box3D
 * step. */
void SV_Grab_Apply (physb3_t *world);

/* Clear any active grab (button released, body destroyed, etc.). */
void SV_Grab_Clear (void);

/* Register cvars and clear state. Call from SV_Box3D_Init. */
void SV_Grab_Init (void);

extern cvar_t sv_grab_strength; /* base player force, newtons */
extern cvar_t sv_grab_mouse;    /* share of full strength per 100 degrees a second of look */

#endif
