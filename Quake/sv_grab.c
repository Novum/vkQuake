/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Player grab of jointed bodies (doors, levers, valves, sliders, props): any
 * node entity with an Interactable and a PhysicsJoint that sv_node_loader.c
 * bound to a Box3D body. Held with the use key, the look moving across it
 * works it as its joint allows: a revolute joint is turned about its axis, a
 * prismatic one pulled along its axis, a fixed one does not give. What each
 * joint takes is sv_grab_joint.c's, which has no engine dependency. */
#include "quakedef.h"
#include "sv_grab.h"
#include "phys_box3d.h"
#include "phys_box3d_torque.h"
#include "sv_box3d.h"
#include "sv_node_loader.h"

cvar_t sv_grab_strength = {"sv_grab_strength", "200", CVAR_ARCHIVE};
cvar_t sv_grab_mouse = {"sv_grab_mouse", "0.4", CVAR_ARCHIVE};

/* How far away a thing can be taken hold of, and how far it is let go of. */
#define SV_GRAB_REACH 96.0f
#define SV_GRAB_LETGO 160.0f

static sv_grab_t sv_grab;

void SV_Grab_Clear (void)
{
	memset (&sv_grab, 0, sizeof (sv_grab));
	sv_grab.body = -1;
}

/* A vector turned by a body's turn, and back. */
static void SV_Grab_Turn (const vec3_t angles, const vec3_t v, vec3_t out, qboolean back)
{
	float q[4];
	PhysB3_AnglesToQuat (angles, q);
	if (back) q[0] = -q[0], q[1] = -q[1], q[2] = -q[2];
	/* v + 2 w (q x v) + 2 q x (q x v) */
	const float t[3] = {2 * (q[1] * v[2] - q[2] * v[1]), 2 * (q[2] * v[0] - q[0] * v[2]), 2 * (q[0] * v[1] - q[1] * v[0])};
	out[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
	out[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
	out[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
}

/* Where the held point is now, in the world. */
static void SV_Grab_HeldPoint (physb3_t *world, vec3_t out)
{
	vec3_t origin, angles, turned;
	PhysB3_Place (world, sv_grab.body, origin, angles, NULL);
	SV_Grab_Turn (angles, sv_grab.grab_point, turned, false);
	VectorAdd (origin, turned, out);
}

/* What the look pulls the held point towards, in the world: a unit direction
 * and how many degrees the look moved. */
static float SV_Grab_Pull (const vec3_t viewangles, const vec2_t mouse_delta, vec3_t pull)
{
	vec3_t forward, right, up;
	AngleVectors ((float *)viewangles, forward, right, up);
	VectorScale (right, mouse_delta[0], pull);
	VectorMA (pull, -mouse_delta[1], up, pull);
	return VectorNormalize (pull);
}

/* How hard the player pulls, 0 to 1, by how fast the look moved: a share of
 * the player's strength. */
static float SV_Grab_Strain (float degrees, float frametime)
{
	const float effort = degrees / q_max (frametime, 0.001f) * sv_grab_mouse.value * 0.01f;
	return q_min (effort, 1.0f);
}

static float SV_Grab_Compute (const vec3_t viewangles, const vec2_t mouse_delta, float frametime, physb3_t *world)
{
	sv_grab.amount = 0;
	sv_grab.applies = SvGrabJoint_Applies (sv_grab.joint);
	if (!sv_grab.active || sv_grab.body < 0) return 0;
	vec3_t held, pull;
	SV_Grab_HeldPoint (world, held);
	const float degrees = SV_Grab_Pull (viewangles, mouse_delta, pull);
	if (!(degrees > 0)) return 0;
	const float strain = SV_Grab_Strain (degrees, frametime), strength = q_max (0.0f, sv_grab_strength.value);
	sv_grab.amount = SvGrabJoint_Amount (sv_grab.joint, sv_grab.joint_point, sv_grab.joint_axis, held, pull, strain, strength, &sv_grab.applies, &sv_grab.lever_arm);
	return sv_grab.amount != 0 ? strain : 0;
}

/* The nearest node entity bound to a jointed body that the eye looks at,
 * within reach. Its body, joint and the point looked at are kept. */
static qboolean SV_Grab_FindTarget (physb3_t *world, const vec3_t vieworg, const vec3_t viewangles)
{
	vec3_t forward, right, up, end;
	AngleVectors ((float *)viewangles, forward, right, up);
	VectorMA (vieworg, SV_GRAB_REACH, forward, end);
	const float point[3] = {0, 0, 0};
	float		best = 2;
	for (int e = svs.maxclients + 1; e < qcvm->num_edicts; ++e)
	{
		edict_t *ent = EDICT_NUM (e);
		if (ent->free || strcmp (PR_GetString (ent->v.classname), "node_entity")) continue;
		const physb3_body_t body = SV_Box3D_BodyOf (ent);
		vec3_t				pivot, axis;
		editor_joint_type_t type;
		if (body < 0 || !SV_NodeLoader_Joint (ent, &type, pivot, axis)) continue;
		boxw_trace_t trace;
		PhysB3_Sweep (world, body, vieworg, end, point, point, &trace);
		if (!(trace.fraction < 1) || !(trace.fraction < best)) continue;
		best = trace.fraction;
		vec3_t hit, origin, angles, from;
		for (int k = 0; k < 3; ++k)
			hit[k] = vieworg[k] + (end[k] - vieworg[k]) * trace.fraction;
		PhysB3_Place (world, body, origin, angles, NULL);
		VectorSubtract (hit, origin, from);
		SV_Grab_Turn (angles, from, sv_grab.grab_point, true);
		sv_grab.body = body;
		sv_grab.entity = e;
		sv_grab.joint = type;
		VectorCopy (pivot, sv_grab.joint_point);
		VectorCopy (axis, sv_grab.joint_axis);
	}
	if (best > 1) return false;
	sv_grab.active = true;
	return true;
}

float SV_Grab_Update (const usercmd_t *cmd, const vec3_t vieworg, const vec3_t viewangles, const vec2_t mouse_delta, float frametime)
{
	(void)cmd;
	physb3_t *world = SV_Box3D_World ();
	if (!world)
	{
		SV_Grab_Clear ();
		return 0;
	}
	if (sv_grab.active)
	{
		/* Let go of what is gone, or has been walked away from. */
		edict_t *ent = sv_grab.entity > 0 && sv_grab.entity < qcvm->num_edicts ? EDICT_NUM (sv_grab.entity) : NULL;
		vec3_t	 held;
		if (!ent || SV_Box3D_BodyOf (ent) != sv_grab.body) SV_Grab_Clear ();
		else
		{
			SV_Grab_HeldPoint (world, held);
			VectorSubtract (held, vieworg, held);
			if (VectorLength (held) > SV_GRAB_LETGO) SV_Grab_Clear ();
		}
	}
	if (!sv_grab.active && !SV_Grab_FindTarget (world, vieworg, viewangles)) return 0;
	return SV_Grab_Compute (viewangles, mouse_delta, frametime, world);
}

void SV_Grab_Apply (physb3_t *world)
{
	if (!world || !sv_grab.active || sv_grab.body < 0 || sv_grab.applies == SV_GRAB_NOTHING || fabsf (sv_grab.amount) < 1e-3f) return;
	vec3_t v;
	SvGrabJoint_Vector (sv_grab.applies, sv_grab.joint_axis, sv_grab.amount, PHYSB3_UNITS_PER_METRE, v);
	if (sv_grab.applies == SV_GRAB_TORQUE) PhysB3_ApplyTorque (world, sv_grab.body, v);
	else PhysB3_ApplyForce (world, sv_grab.body, v);
}

void SV_Grab_Init (void)
{
	Cvar_RegisterVariable (&sv_grab_strength);
	Cvar_RegisterVariable (&sv_grab_mouse);
	SV_Grab_Clear ();
}
