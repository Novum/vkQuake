/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Player grab of hinged bodies (doors, levers). */
#include "quakedef.h"
#include "sv_grab.h"
#include "phys_box3d.h"
#include "sv_box3d.h"

cvar_t sv_grab_strength = {"sv_grab_strength", "200", CVAR_ARCHIVE};
cvar_t sv_grab_mouse = {"sv_grab_mouse", "0.4", CVAR_ARCHIVE};

static sv_grab_t sv_grab;

void SV_Grab_Clear (void)
{
	memset (&sv_grab, 0, sizeof (sv_grab));
	sv_grab.body = -1;
}

static float SV_Grab_ComputeTorque (const vec2_t mouse_delta, float frametime, physb3_t *world)
{
	(void)frametime;
	if (!sv_grab.active || sv_grab.body < 0 || sv_grab.lever_arm < 1.0f)
		return 0;

	vec3_t forward, right, up;
	AngleVectors (vec3_origin, forward, right, up);

	const float mouse_scale = sv_grab_mouse.value;
	vec3_t force_dir;
	VectorScale (right, mouse_delta[0] * mouse_scale, force_dir);
	VectorMA (force_dir, -mouse_delta[1] * mouse_scale, up, force_dir);

	const float along = DotProduct (force_dir, sv_grab.hinge_axis);
	VectorMA (force_dir, -along, sv_grab.hinge_axis, force_dir);

	float want_torque = VectorLength (force_dir) * sv_grab.lever_arm;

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
			strain = want_torque / max_torque;
		if (mass > 50.0f)
			want_torque *= 50.0f / mass;
	}

	sv_grab.strength = want_torque;
	return strain;
}

/* Find a nearby entity that the node loader marked as grabbable. */
static edict_t *SV_Grab_FindTarget (const vec3_t vieworg)
{
	for (int e = 1; e < qcvm->num_edicts; ++e)
	{
		edict_t *ent = EDICT_NUM (e);
		if (ent->free) continue;
		if (strcmp (PR_GetString (ent->v.classname), "node_entity")) continue;
		/* Loader sets MOVETYPE_PUSH on Interactable + PhysicsJoint nodes. */
		if (ent->v.movetype != MOVETYPE_PUSH) continue;
		vec3_t delta;
		VectorSubtract (ent->v.origin, vieworg, delta);
		if (VectorLength (delta) < 128.0f)
			return ent;
	}
	return NULL;
}

float SV_Grab_Update (const usercmd_t *cmd, const vec3_t vieworg, const vec3_t viewangles,
                      const vec2_t mouse_delta, float frametime)
{
	(void)cmd;
	(void)viewangles;
	if (!sv_grab.active)
	{
		edict_t *target = SV_Grab_FindTarget (vieworg);
		if (target)
		{
			sv_grab.active = true;
			sv_grab.body = 0; /* placeholder until physics body is linked */
			sv_grab.lever_arm = 32.0f;
			sv_grab.hinge_axis[2] = 1.0f;
		}
		else
			return 0;
	}

	physb3_t *world = SV_Box3D_World ();
	if (!world) return 0;
	return SV_Grab_ComputeTorque (mouse_delta, frametime, world);
}

void SV_Grab_ApplyTorque (physb3_t *world)
{
	(void)world;
	if (!sv_grab.active || fabsf (sv_grab.strength) < 1.0f) return;
	/* Torque apply still needs the PhysB3 wrapper. Strength is computed. */
}

void SV_Grab_Init (void)
{
	Cvar_RegisterVariable (&sv_grab_strength);
	Cvar_RegisterVariable (&sv_grab_mouse);
	SV_Grab_Clear ();
}
