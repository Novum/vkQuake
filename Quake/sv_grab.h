/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Player grab of hinged bodies (doors, levers). See sv_grab.c. */

#ifndef SV_GRAB_H
#define SV_GRAB_H

#include "phys_box3d.h"

/* What the player is currently holding. One at a time. */
typedef struct
{
	physb3_body_t body;         /* the Box3D body, or -1 */
	int           entity;       /* the entity it moves */
	vec3_t        hinge_axis;   /* unit axis of the revolute joint, in world space */
	vec3_t        hinge_point;  /* a point on the hinge axis, in world space */
	vec3_t        grab_point;   /* where the ray hit, in the body's local frame */
	float         lever_arm;    /* perpendicular distance from hinge axis to grab point, in units */
	float         strength;     /* signed torque about hinge_axis to apply this frame, N units */
	qboolean      active;
} sv_grab_t;

/* Called once per server frame before the Box3D step. vieworg is the eye,
 * viewangles the player's v_angle. mouse_delta is how far the look moved
 * since the last frame, in degrees: x to the right, y down.
 * Returns the strain (0 = effortless, 1 = at the strength limit). */
float SV_Grab_Update (const usercmd_t *cmd, const vec3_t vieworg, const vec3_t viewangles,
                      const vec2_t mouse_delta, float frametime);

/* Apply the torque that SV_Grab_Update computed. Call after the grab has
 * been updated and before or inside the Box3D step. */
void SV_Grab_ApplyTorque (physb3_t *world);

/* Clear any active grab (button released, body destroyed, etc.). */
void SV_Grab_Clear (void);

/* Register cvars and clear state. Call from SV_Box3D_Init. */
void SV_Grab_Init (void);

extern cvar_t sv_grab_strength; /* base player force, newtons */
extern cvar_t sv_grab_mouse;    /* share of full strength per 100 degrees a second of look */

#endif
