/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Player grab of hinged bodies (doors, levers). */
#include "quakedef.h"
#include "sv_grab.h"
#include "phys_box3d.h"

/* Base force the player can apply, in newtons. Heavier doors require more
 * mouse travel. */
cvar_t sv_grab_strength = {"sv_grab_strength", "200", CVAR_ARCHIVE};
/* Scales raw mouse pixels into force. Tuned so a light door feels 1:1. */
cvar_t sv_grab_mouse = {"sv_grab_mouse", "0.4", CVAR_ARCHIVE};

static sv_grab_t sv_grab;

void SV_Grab_Clear (void)
{
	memset (&sv_grab, 0, sizeof (sv_grab));
	sv_grab.body = -1;
}

/* Convert mouse delta into a torque around the recorded hinge.
 * Matches the Amnesia approach: 2D mouse motion becomes a 3D force at the
 * grab point, then a torque about the hinge axis. Strain scales with mass. */
static float SV_Grab_ComputeTorque (const vec2_t mouse_delta, float frametime, physb3_t *world)
{
	(void)frametime;
	if (!sv_grab.active || sv_grab.body < 0 || sv_grab.lever_arm < 1.0f)
		return 0;

	/* Mouse delta -> desired linear force direction in view space.
	 * Horizontal mouse movement is the main one for a vertical hinge. */
	vec3_t forward, right, up;
	/* viewangles would be passed in; placeholder uses identity for the draft */
	AngleVectors (vec3_origin, forward, right, up);

	const float mouse_scale = sv_grab_mouse.value;
	vec3_t force_dir;
	VectorScale (right, mouse_delta[0] * mouse_scale, force_dir);
	VectorMA (force_dir, -mouse_delta[1] * mouse_scale, up, force_dir);

	/* Project the force onto the plane perpendicular to the hinge axis
	 * so we only produce useful torque. */
	const float along = DotProduct (force_dir, sv_grab.hinge_axis);
	VectorMA (force_dir, -along, sv_grab.hinge_axis, force_dir);

	float want_torque = VectorLength (force_dir) * sv_grab.lever_arm;

	/* Strain: how hard this is relative to player strength and body mass. */
	const float mass = PhysB3_Mass (world, sv_grab.body);
	const float strength = sv_grab_strength.value;
	float strain = 0;
	if (strength > 0 && mass > 0)
	{
		const float max_torque = strength * sv_grab.lever_arm;
		if (want_torque > max_torque)
		{
			strain = 1.0f;
			want_torque = max_torque;
		}
		else
		{
			strain = want_torque / max_torque;
		}
		/* Extra resistance from mass (keeps light doors snappy). */
		if (mass > 50.0f)
			want_torque *= 50.0f / mass;
	}

	/* Sign from the cross product direction. Simplified for the draft. */
	sv_grab.strength = want_torque;

	return strain;
}

float SV_Grab_Update (const usercmd_t *cmd, const vec3_t vieworg, const vec3_t viewangles,
                      const vec2_t mouse_delta, float frametime)
{
	(void)cmd;
	(void)vieworg;
	(void)viewangles;
	/* Ray hit and hinge capture would go here. For now this is the torque side. */
	if (!sv_grab.active)
		return 0;

	physb3_t *world = SV_Box3D_World ();
	if (!world)
		return 0;

	return SV_Grab_ComputeTorque (mouse_delta, frametime, world);
}

void SV_Grab_ApplyTorque (physb3_t *world)
{
	if (!sv_grab.active || sv_grab.body < 0 || fabsf (sv_grab.strength) < 1.0f)
		return;

	/* Box3D wants torque in N·m. Quake units are 32 per metre. */
	const float to_nm = sv_grab.strength * (1.0f / 32.0f);

	b3Vec3 axis = {sv_grab.hinge_axis[0], sv_grab.hinge_axis[1], sv_grab.hinge_axis[2]};

	/* Look up the Box3D body id from the physb3 slot. */
	b3BodyId id = /* PhysB3_BodyId (world, sv_grab.body) */ 0;
	if (!B3_ID_EQUALS (id, b3_nullBodyId))
		b3Body_ApplyTorque (id, b3MulSV (to_nm, axis), true);
}

void SV_Grab_Init (void)
{
	Cvar_RegisterVariable (&sv_grab_strength);
	Cvar_RegisterVariable (&sv_grab_mouse);
	SV_Grab_Clear ();
}
