/*
Copyright (C) 1996-2001 Id Software, Inc.
Copyright (C) 2002-2009 John Fitzgibbons and others
Copyright (C) 2010-2014 QuakeSpasm developers

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.

See the GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.

*/
// server/physics.c

#include "quakedef.h"
#include "pushers.h"

/*


pushmove objects do not obey gravity, and do not interact with each other or trigger fields, but block normal movement and push normal objects when they move.

onground is set for toss objects when they come to a complete rest.  it is set for steping or walking objects

doors, plats, etc are SOLID_BSP, and MOVETYPE_PUSH
bonus items are SOLID_TRIGGER touch, and MOVETYPE_TOSS
corpses are SOLID_NOT and MOVETYPE_TOSS
crates are SOLID_BBOX and MOVETYPE_TOSS
walking monsters are SOLID_SLIDEBOX and MOVETYPE_STEP
flying/floating monsters are SOLID_SLIDEBOX and MOVETYPE_FLY

solid_edge items only clip against bsp models.

*/

cvar_t sv_friction = {"sv_friction", "4", CVAR_NOTIFY | CVAR_SERVERINFO};
cvar_t sv_stopspeed = {"sv_stopspeed", "100", CVAR_NONE};
cvar_t sv_gravity = {"sv_gravity", "800", CVAR_NOTIFY | CVAR_SERVERINFO};
cvar_t sv_maxvelocity = {"sv_maxvelocity", "2000", CVAR_NONE};
cvar_t sv_nostep = {"sv_nostep", "0", CVAR_NONE};
cvar_t sv_freezenonclients = {"sv_freezenonclients", "0", CVAR_NONE};
cvar_t sv_gameplayfix_spawnbeforethinks = {"sv_gameplayfix_spawnbeforethinks", "0", CVAR_NONE};
cvar_t sv_gameplayfix_bouncedownslopes = {"sv_gameplayfix_bouncedownslopes", "1", CVAR_NONE}; // fixes grenades making horrible noises on slopes.
cvar_t sv_fastpushmove = {"sv_fastpushmove", "1", CVAR_NONE};								  // Use the spatial grid for pusher queries.
cvar_t sv_analyticphysics = {"sv_analyticphysics", "1", CVAR_NONE}; // gravity/friction integration matches 72Hz physics at any tick rate

qboolean sv_analyticphysics_frame = true; // sv_analyticphysics latched per SV_Physics, QC can flip the cvar mid-tick

#define MOVE_EPSILON 0.01

double sv_speeds_think_ms;
int	   sv_speeds_thinks;

static void SV_TossMove (edict_t *ent, sv_pusher_mode_t mode);

/*
================
SV_CheckAllEnts
================
*/
void SV_CheckAllEnts (void)
{
	int		 e;
	edict_t *check;

	// see if any solid entities are inside the final position
	check = NEXT_EDICT (qcvm->edicts);
	for (e = 1; e < qcvm->num_edicts; e++, check = NEXT_EDICT (check))
	{
		if (check->free)
			continue;
		if (check->v.movetype == MOVETYPE_PUSH || check->v.movetype == MOVETYPE_NONE || check->v.movetype == MOVETYPE_NOCLIP)
			continue;

		if (SV_TestEntityPosition (check))
			Con_Printf ("entity in invalid position\n");
	}
}

static float SV_BoundVelocity (float v)
{
	if (v > sv_maxvelocity.value)
		return sv_maxvelocity.value;
	if (v < -sv_maxvelocity.value)
		return -sv_maxvelocity.value;
	return v;
}

/*
================
SV_CheckVelocity
================
*/
void SV_CheckVelocity (edict_t *ent)
{
	for (int i = 0; i < 3; i++)
	{
		if (IS_NAN (ent->v.velocity[i]))
		{
			Con_DPrintf ("Got a NaN velocity on %s\n", PR_GetString (ent->v.classname));
			ent->v.velocity[i] = 0;
		}
		if (IS_NAN (ent->v.origin[i]))
		{
			Con_DPrintf ("Got a NaN origin on %s\n", PR_GetString (ent->v.classname));
			ent->v.origin[i] = 0;
		}
		ent->v.velocity[i] = SV_BoundVelocity (ent->v.velocity[i]);
	}
}

/*
=============
SV_RunThink

Runs thinking code if time.  There is some play in the exact time the think
function will be called, because it is called before any movement is done
in a frame.  Not used for pushmove objects, because they must be exact.
Returns false if the entity removed itself.
=============
*/
static qboolean SV_RunThink (edict_t *ent, sv_client_move_frame_t *client)
{
	float	 thinktime;
	double	 think_start = 0;
	qboolean alive;

	thinktime = ent->v.nextthink;
	if (thinktime <= 0 || thinktime > qcvm->time + host_frametime)
		return true;

	if (sv_speeds.value && qcvm == &sv.qcvm)
		think_start = Sys_DoubleTime ();

	if (thinktime < qcvm->time)
		thinktime = qcvm->time; // don't let things stay in the past.
								// it is possible to start that way
								// by a trigger with a local time.

	ent->oldthinktime = thinktime;
	ent->oldframe = ent->v.frame; // johnfitz

	ent->v.nextthink = 0;
	pr_global_struct->time = thinktime;
	pr_global_struct->self = EDICT_TO_PROG (ent);
	pr_global_struct->other = EDICT_TO_PROG (qcvm->edicts);
	ED_Retain (ent);
	PR_ExecuteProgram (ent->v.think);

	ent->lastthink = 0;
	alive = !ent->free;
	if (alive && ent->v.nextthink > 0 && ent->v.nextthink - thinktime < 0.105f)
	{
		edict_t *floor = SV_GroundEntity (ent);
		if (floor && !floor->free && floor->v.nextthink > floor->v.ltime)
		{
			// Predict only whole ticks, stopping at the floor's next think.
			const int	ticks = (int)((ent->v.nextthink - qcvm->time) / host_frametime);
			const float time = q_min (ticks * host_frametime, floor->v.nextthink - floor->v.ltime);
			VectorMA (ent->v.origin, time, floor->v.velocity, ent->predthinkpos);
			if (!VectorCompare (floor->v.velocity, vec3_origin))
				ent->lastthink = thinktime;
		}
	}
	ED_Release (ent);

	if (think_start != 0)
	{
		sv_speeds_think_ms += (Sys_DoubleTime () - think_start) * 1000.0;
		sv_speeds_thinks++;
	}

	if (client && alive)
		SV_UpdateClientMoveFrameAfterQC (ent, client);
	return alive;
}

/*
==================
SV_Impact

Two entities have touched, so run their touch functions
==================
*/
static void SV_Impact (edict_t *e1, edict_t *e2)
{
	assert (!e1->free && !e2->free);

	int old_self, old_other, e1_prog, e2_prog;

	old_self = pr_global_struct->self;
	old_other = pr_global_struct->other;
	e1_prog = EDICT_TO_PROG (e1);
	e2_prog = EDICT_TO_PROG (e2);

	pr_global_struct->time = qcvm->time;
	ED_Retain (e1);
	ED_Retain (e2);

	if (e1->v.touch && e1->v.solid != SOLID_NOT)
	{
		pr_global_struct->self = e1_prog;
		pr_global_struct->other = e2_prog;
		PR_ExecuteProgram (e1->v.touch);
	}

	// Run e2's touch function if e2 survives e1's callback.
	if (!e2->free && e2->v.touch && e2->v.solid != SOLID_NOT)
	{
		pr_global_struct->self = e2_prog;
		pr_global_struct->other = e1_prog;
		PR_ExecuteProgram (e2->v.touch);
	}

	ED_Release (e2);
	ED_Release (e1);

	pr_global_struct->self = old_self;
	pr_global_struct->other = old_other;
}

// Remove the component into the impact plane. Tosses may bounce.
#define STOP_EPSILON 0.1

static void ClipVelocity (const vec3_t in, const vec3_t normal, vec3_t out, float overbounce)
{
	const float backoff = DotProduct (in, normal) * overbounce;
	for (int i = 0; i < 3; ++i)
	{
		const float change = normal[i] * backoff;
		out[i] = in[i] - change;
		if (fabsf (out[i]) < STOP_EPSILON)
			out[i] = 0;
	}
}

static qboolean SV_ClipPusherSide (trace_t *trace, const sv_client_move_frame_t *frame)
{
	vec3_t tangent_normal;
	if (!frame || trace->ent != frame->floor)
		return false;

	const float support_dot = DotProduct (trace->plane.normal, frame->support_normal);
	if (support_dot > MIN_WALK_NORMAL || support_dot <= 0)
		return false;

	// While walking on a pusher, a non-floor contact with that same pusher is
	// lateral support geometry.  Clip against its tangent component so it can't
	// inject velocity away from the support plane the client is standing on.
	VectorMA (trace->plane.normal, -support_dot, frame->support_normal, tangent_normal);
	if (VectorNormalize (tangent_normal) <= DIST_EPSILON)
		return false;

	VectorCopy (tangent_normal, trace->plane.normal);
	return true;
}

/*
============
SV_FlyMove

The basic solid body movement clip that slides along multiple planes
Returns the clipflags if the velocity was modified (hit something solid)
1 = floor
2 = wall / step
4 = dead stop
If steptrace is not NULL, the trace of any vertical wall hit will be stored
If move_velocity is supplied, use it for sweeps and clip both velocities.
The stored entity velocity must already include the full gravity update.
============
*/
static int SV_FlyMove (edict_t *ent, float time, const vec3_t move_velocity, trace_t *steptrace, const sv_client_move_frame_t *frame)
{
	// Each bump can add at most one plane.
	vec3_t planes[4];
	int	   numplanes = 0, blocked = 0;
	float  time_left = time;
	vec3_t primal_velocity, original_velocity, original_end_velocity, sweep_velocity;

	// allsolid returns both blocked bits without a wall trace.
	if (steptrace)
		steptrace->ent = NULL;
	VectorCopy (move_velocity ? move_velocity : ent->v.velocity, sweep_velocity);
	VectorCopy (sweep_velocity, original_velocity);
	VectorCopy (sweep_velocity, primal_velocity);
	VectorCopy (ent->v.velocity, original_end_velocity);
	for (int bump = 0; bump < countof (planes); ++bump)
	{
		if (!sweep_velocity[0] && !sweep_velocity[1] && !sweep_velocity[2])
			break;

		vec3_t end;
		VectorMA (ent->v.origin, time_left, sweep_velocity, end);
		trace_t trace = SV_Move (ent->v.origin, ent->v.mins, ent->v.maxs, end, false, ent);

		if (trace.allsolid)
		{ // entity is trapped in another solid
			VectorCopy (vec3_origin, ent->v.velocity);
			return 3;
		}

		if (trace.fraction > 0)
		{ // actually covered some distance
			VectorCopy (trace.endpos, ent->v.origin);
			VectorCopy (sweep_velocity, original_velocity);
			VectorCopy (ent->v.velocity, original_end_velocity);
			numplanes = 0;
		}

		if (trace.fraction == 1)
			break; // moved the entire distance

		if (!trace.ent)
			Sys_Error ("SV_FlyMove: !trace.ent");

		const qboolean side = SV_ClipPusherSide (&trace, frame);

		if (!side && trace.plane.normal[2] > MIN_WALK_NORMAL)
		{
			blocked |= 1; // floor
			if (trace.ent->v.solid == SOLID_BSP)
			{
				ent->v.flags = (int)ent->v.flags | FL_ONGROUND;
				ent->v.groundentity = EDICT_TO_PROG (trace.ent);
			}
		}
		else if (side || !trace.plane.normal[2])
		{
			blocked |= 2; // step
			if (steptrace)
				*steptrace = trace; // save for player extrafriction
		}

		assert_always (!ent->free);
		vec3_t impact_velocity;
		VectorCopy (ent->v.velocity, impact_velocity);
		SV_Impact (ent, trace.ent);
		if (ent->free)
			break; // removed by the impact function

		time_left -= time_left * trace.fraction;

		VectorCopy (trace.plane.normal, planes[numplanes]);
		numplanes++;

		// Both velocities must clear every other plane, even near a jump's apex.
		int i;
		for (i = 0; i < numplanes; i++)
		{
			vec3_t new_velocity, new_end_velocity;
			int	   j;
			ClipVelocity (original_velocity, planes[i], new_velocity, 1);
			ClipVelocity (original_end_velocity, planes[i], new_end_velocity, 1);
			for (j = 0; j < numplanes; j++)
				if (j != i && (DotProduct (new_velocity, planes[j]) < 0 || DotProduct (new_end_velocity, planes[j]) < 0))
					break;
			if (j != numplanes)
				continue;
			VectorCopy (new_velocity, sweep_velocity);
			VectorCopy (new_end_velocity, ent->v.velocity);
			break;
		}

		if (i == numplanes)
		{ // go along the crease
			if (numplanes != 2)
			{
				VectorCopy (vec3_origin, ent->v.velocity);
				return 7;
			}
			// Only a crease uses the live velocities. A replacement from
			// QuakeC doesn't inherit the previous gravity sweep bias.
			if (!VectorCompare (ent->v.velocity, impact_velocity))
				VectorCopy (ent->v.velocity, sweep_velocity);
			vec3_t dir;
			float  d;
			CrossProduct (planes[0], planes[1], dir);
			d = DotProduct (dir, sweep_velocity);
			VectorScale (dir, d, sweep_velocity);
			d = DotProduct (dir, ent->v.velocity);
			VectorScale (dir, d, ent->v.velocity);
		}

		// Stop before reversing direction in a sloping corner.
		if (DotProduct (sweep_velocity, primal_velocity) <= 0)
		{
			VectorCopy (vec3_origin, ent->v.velocity);
			return blocked;
		}
	}

	return blocked;
}

static float SV_EntGravity (edict_t *ent)
{
	eval_t *val = GetEdictFieldValue (ent, ED_FindFieldOffset ("gravity"));
	return (val && val->_float) ? val->_float : 1.0f;
}

/*
============
SV_AddGravity

Apply gravity fully before movement and touch callbacks.
The separate sweep velocity preserves the canonical 72Hz freefall trajectory.
Clip both velocities on impact; no post-movement gravity update is needed.
============
*/
static void SV_AddGravity (edict_t *ent, vec3_t move_velocity)
{
	const float	 gravity = SV_EntGravity (ent) * sv_gravity.value;
	const double move_time = sv_analyticphysics_frame ? (host_frametime + 1.0 / MAX_PHYSICS_FREQ) * 0.5 : host_frametime;

	VectorCopy (ent->v.velocity, move_velocity);
	move_velocity[2] -= gravity * move_time;
	ent->v.velocity[2] -= gravity * host_frametime;
}

trace_t SV_TracePush (edict_t *ent, vec3_t end, const sv_ignore_edicts_t *ignore_mask, sv_pusher_mode_t mode)
{
	int type = MOVE_NORMAL;
	if (ent->v.movetype == MOVETYPE_FLYMISSILE)
		type = MOVE_MISSILE;
	else if (ent->v.solid == SOLID_TRIGGER || ent->v.solid == SOLID_NOT)
		type = MOVE_NOMONSTERS;
	trace_t trace = SV_MoveWithEdictIgnoreMask (ent->v.origin, ent->v.mins, ent->v.maxs, end, type, ent, ignore_mask);

	// A sweep starting in solid registers no impact. Recover a shallow
	// floor overlap and repeat the original sweep from the surface.
	trace_t floor;
	if (trace.startsolid && mode == PUSHER_CONTACTS && SV_TraceOverlappingFloor (ent, &floor))
		trace = SV_MoveWithEdictIgnoreMask (floor.endpos, ent->v.mins, ent->v.maxs, end, type, ent, ignore_mask);

	if (trace.ent)
		assert_always (!trace.ent->free);

	return trace;
}

// Linking can run a trigger before the impact callback. Keep both slots
// alive until we know which participants survived.
void SV_ApplyPushTrace (edict_t *ent, const trace_t *trace)
{
	VectorCopy (trace->endpos, ent->v.origin);

	ED_Retain (ent);
	if (trace->ent)
		ED_Retain (trace->ent);

	SV_LinkEdict (ent, true);

	if (!ent->free && trace->ent && !trace->ent->free)
		SV_Impact (ent, trace->ent);

	if (trace->ent)
		ED_Release (trace->ent);
	ED_Release (ent);
}

// Ordinary step and toss moves always apply the sweep.
static trace_t SV_PushEntityTo (edict_t *ent, vec3_t end, sv_pusher_mode_t mode)
{
	trace_t trace = SV_TracePush (ent, end, NULL, mode);
	SV_ApplyPushTrace (ent, &trace);
	return trace;
}

/*
===============================================================================

CLIENT MOVEMENT

===============================================================================
*/

/*
=============
SV_CheckStuck

This is a big hack to try and fix the rare case of getting stuck in the world
clipping hull.
=============
*/
static void SV_CheckStuck (edict_t *ent, sv_client_move_frame_t *frame)
{
	int	   i, j;
	int	   z;
	vec3_t org;

	const sv_ignore_edicts_t ignore = {.pusher = frame->floor};
	if (!SV_TestEntityPositionWithIgnoreMask (ent, frame->floor ? &ignore : NULL))
	{
		VectorCopy (ent->v.origin, ent->v.oldorigin);
		return;
	}

	frame->settled = false;
	VectorCopy (ent->v.origin, org);
	VectorCopy (ent->v.oldorigin, ent->v.origin);
	if (!SV_TestEntityPosition (ent))
	{
		Con_DPrintf ("Unstuck.\n");
		SV_LinkEdict (ent, true);
		return;
	}

	for (z = 0; z < STEPSIZE; z++)
		for (i = -1; i <= 1; i++)
			for (j = -1; j <= 1; j++)
			{
				ent->v.origin[0] = org[0] + i;
				ent->v.origin[1] = org[1] + j;
				ent->v.origin[2] = org[2] + z;
				if (!SV_TestEntityPosition (ent))
				{
					Con_DPrintf ("Unstuck.\n");
					SV_LinkEdict (ent, true);
					return;
				}
			}

	VectorCopy (org, ent->v.origin);
	Con_DPrintf ("player is stuck.\n");
}

/*
=============
SV_CheckWater
=============
*/
static qboolean SV_CheckWater (edict_t *ent)
{
	vec3_t point;
	int	   cont;

	point[0] = ent->v.origin[0];
	point[1] = ent->v.origin[1];
	point[2] = ent->v.origin[2] + ent->v.mins[2] + 1;

	ent->v.waterlevel = 0;
	ent->v.watertype = CONTENTS_EMPTY;
	cont = SV_PointContents (point);
	if (cont <= CONTENTS_WATER)
	{
		ent->v.watertype = cont;
		ent->v.waterlevel = 1;
		point[2] = ent->v.origin[2] + (ent->v.mins[2] + ent->v.maxs[2]) * 0.5;
		cont = SV_PointContents (point);
		if (cont <= CONTENTS_WATER)
		{
			ent->v.waterlevel = 2;
			point[2] = ent->v.origin[2] + ent->v.view_ofs[2];
			cont = SV_PointContents (point);
			if (cont <= CONTENTS_WATER)
				ent->v.waterlevel = 3;
		}
	}

	return ent->v.waterlevel > 1;
}

/*
============
SV_WallFriction

============
*/
static void SV_WallFriction (edict_t *ent, trace_t *trace)
{
	vec3_t forward, right, up;
	float  d, i;
	vec3_t into, side;

	AngleVectors (ent->v.v_angle, forward, right, up);
	d = DotProduct (trace->plane.normal, forward);

	d += 0.5;
	if (d >= 0)
		return;

	// cut the tangential velocity
	i = DotProduct (trace->plane.normal, ent->v.velocity);
	VectorScale (trace->plane.normal, i, into);
	VectorSubtract (ent->v.velocity, into, side);

	ent->v.velocity[0] = side[0] * (1 + d);
	ent->v.velocity[1] = side[1] * (1 + d);
}

// Retry a stalled step from two units away. The first successful
// offset wins, so keep the original axial and diagonal order.
static int SV_TryUnstick (edict_t *ent, const vec3_t oldvel, trace_t *steptrace, sv_pusher_mode_t mode)
{
	static const vec3_t offsets[] = {{2, 0, 0}, {0, 2, 0}, {-2, 0, 0}, {0, -2, 0}, {2, 2, 0}, {-2, 2, 0}, {2, -2, 0}, {-2, -2, 0}};
	vec3_t				oldorg, dest;
	VectorCopy (ent->v.origin, oldorg);
	for (int i = 0; i < countof (offsets); ++i)
	{
		VectorAdd (oldorg, offsets[i], dest);
		SV_PushEntityTo (ent, dest, mode);

		// retry the original move
		ent->v.velocity[0] = oldvel[0];
		ent->v.velocity[1] = oldvel[1];
		ent->v.velocity[2] = 0;
		const int clip = SV_FlyMove (ent, 0.1, NULL, steptrace, NULL);
		if (fabs (oldorg[1] - ent->v.origin[1]) > 4 || fabs (oldorg[0] - ent->v.origin[0]) > 4)
			return clip;

		// go back to the original pos and try again
		VectorCopy (oldorg, ent->v.origin);
	}

	VectorCopy (vec3_origin, ent->v.velocity);
	return 7; // still not moving
}

/*
=====================
SV_WalkMove

Only used by players
======================
*/
static void SV_WalkMove (edict_t *ent, const sv_client_move_frame_t *move_frame, const vec3_t move_velocity, sv_pusher_mode_t mode)
{
	vec3_t	upmove, downmove;
	vec3_t	oldorg, oldvel;
	vec3_t	nosteporg, nostepvel;
	int		clip;
	int		oldonground;
	trace_t steptrace, downtrace;

	//
	// do a regular slide move unless it looks like you ran into a step
	//
	oldonground = (int)ent->v.flags & FL_ONGROUND;
	ent->v.flags = (int)ent->v.flags & ~FL_ONGROUND;

	VectorCopy (ent->v.origin, oldorg);
	VectorCopy (ent->v.velocity, oldvel);

	clip = SV_FlyMove (ent, host_frametime, move_velocity, NULL, move_frame);

	if (!(clip & 2))
	{
		SV_GroundClientOnFloor (ent, move_frame);
		return; // move didn't block on a step
	}

	if (!oldonground && ent->v.waterlevel == 0)
		return; // don't stair up while jumping

	if (ent->v.movetype != MOVETYPE_WALK)
		return; // gibbed by a trigger

	if (sv_nostep.value)
		return;

	if ((int)sv_player->v.flags & FL_WATERJUMP)
		return;

	VectorCopy (ent->v.origin, nosteporg);
	VectorCopy (ent->v.velocity, nostepvel);

	//
	// try moving up and forward to go up a step
	//
	VectorCopy (oldorg, ent->v.origin); // back to start pos

	VectorCopy (ent->v.origin, upmove);
	upmove[2] += STEPSIZE;

	// move up
	SV_PushEntityTo (ent, upmove, mode); // FIXME: don't link?

	// move forward
	ent->v.velocity[0] = oldvel[0];
	ent->v.velocity[1] = oldvel[1];
	ent->v.velocity[2] = 0;
	clip = SV_FlyMove (ent, host_frametime, NULL, &steptrace, move_frame);

	// check for stuckness, possibly due to the limited precision of floats
	// in the clipping hulls. Disable when using pr_checkextension to avoid
	// https://github.com/Shpoike/Quakespasm/issues/50.
	if (clip && !pr_checkextension.value && fabs (oldorg[1] - ent->v.origin[1]) < DIST_EPSILON && fabs (oldorg[0] - ent->v.origin[0]) < DIST_EPSILON)
		clip = SV_TryUnstick (ent, oldvel, &steptrace, mode);

	// extra friction based on view angle
	if ((clip & 2) && steptrace.ent)
		SV_WallFriction (ent, &steptrace);

	// move down
	VectorCopy (ent->v.origin, downmove);
	downmove[2] += -STEPSIZE + move_velocity[2] * host_frametime;
	downtrace = SV_PushEntityTo (ent, downmove, mode); // FIXME: don't link?

	if (downtrace.plane.normal[2] > MIN_WALK_NORMAL)
	{
		if (ent->v.solid == SOLID_BSP ||
			(SV_SolidFloor (move_frame->floor) && (downtrace.ent == move_frame->floor || SV_PushersMoveTogether (move_frame->floor, downtrace.ent))))
		{
			ent->v.flags = (int)ent->v.flags | FL_ONGROUND;

			// SV_PushEntityTo() calls SV_LinkEdict (true) that could free downtrace.ent
			if (downtrace.ent && !downtrace.ent->free)
				ent->v.groundentity = EDICT_TO_PROG (downtrace.ent);
		}
	}
	else
	{
		// if the push down didn't end up on good ground, use the move without
		// the step up.  This happens near wall / slope combinations, and can
		// cause the player to hop up higher on a slope too steep to climb
		VectorCopy (nosteporg, ent->v.origin);
		VectorCopy (nostepvel, ent->v.velocity);
		SV_GroundClientOnFloor (ent, move_frame);
	}
}

/*
================
SV_Physics_Client

Player character actions
================
*/
static void SV_Physics_ClientWalk (edict_t *ent, sv_client_move_frame_t *move_frame, sv_pusher_mode_t mode)
{
	vec3_t	 move_velocity, old_velocity;
	qboolean supported;
	qboolean in_water;
	qboolean apply_gravity;

	supported = move_frame->floor != NULL;
	in_water = SV_CheckWater (ent);
	apply_gravity = !supported && !in_water && !((int)ent->v.flags & FL_WATERJUMP);

	if (apply_gravity)
		SV_AddGravity (ent, move_velocity);
	else
	{
		if (supported)
			ent->v.velocity[2] = 0;
		VectorCopy (ent->v.velocity, move_velocity);
	}

	VectorCopy (ent->v.velocity, old_velocity);
	SV_CheckStuck (ent, move_frame);
	assert_always (!ent->free);
	// The post-think trace already found this idle rider exactly on the floor.
	if (supported && move_frame->settled && VectorCompare (move_velocity, vec3_origin))
		return;
	// Unsticking can touch a trigger that replaces the velocity.
	if (!VectorCompare (ent->v.velocity, old_velocity))
		VectorCopy (ent->v.velocity, move_velocity);
	SV_WalkMove (ent, move_frame, move_velocity, mode);
	if (apply_gravity && move_frame->released_floor)
		SV_CheckReleasedFloor (ent, move_frame->released_floor, move_velocity);
}

static void SV_Physics_Client (edict_t *ent, int num, sv_pusher_mode_t mode)
{
	sv_client_move_frame_t move_frame = {0};
	edict_t				  *retained_floor;
	qboolean			   wasunderwater, forceunderwater;

	if (mode == PUSHER_CONTACTS)
		SV_UpdatePusherSupport (num, &move_frame);

	if (!svs.clients[num - 1].active)
		return; // unconnected slot

	if (!svs.clients[num - 1].knowntoqc && sv_gameplayfix_spawnbeforethinks.value)
		return; // don't spam prethinks before we called putclientinserver.

	ED_Retain (ent);
	retained_floor = move_frame.floor;
	if (retained_floor)
		ED_Retain (retained_floor);

	//
	// call standard client pre-think
	//
	pr_global_struct->time = qcvm->time;
	pr_global_struct->self = EDICT_TO_PROG (ent);
	PR_ExecuteProgram (pr_global_struct->PlayerPreThink);

	assert_always (!ent->free);

	SV_UpdateClientMoveFrameAfterQC (ent, &move_frame);

	//
	// do a move
	//
	SV_CheckVelocity (ent);

	// Legacy modes select movement before the scheduled think. Contact
	// mode honors a change of movetype immediately, including a launch.
	const int movetype = (int)ent->v.movetype;
	if (!SV_RunThink (ent, &move_frame))
		goto done;

	switch (mode == PUSHER_CONTACTS ? (int)ent->v.movetype : movetype)
	{
	case MOVETYPE_NONE:
		break;

	case MOVETYPE_WALK:
		SV_Physics_ClientWalk (ent, &move_frame, mode);
		break;

	case MOVETYPE_TOSS:
	case MOVETYPE_BOUNCE:
	case MOVETYPE_GIB:
		SV_TossMove (ent, mode);
		break;

	case MOVETYPE_FLY:
		SV_FlyMove (ent, host_frametime, NULL, NULL, NULL);
		break;

	case MOVETYPE_NOCLIP:
		VectorMA (ent->v.origin, host_frametime, ent->v.velocity, ent->v.origin);
		break;

	default:
		Host_EndGame ("SV_Physics_client: bad movetype %i", (int)ent->v.movetype);
	}

	//
	// call standard player post-think
	//
	SV_LinkEdict (ent, true);

	assert_always (!ent->free);

	wasunderwater = ent->v.waterlevel >= 3;

	pr_global_struct->time = qcvm->time;
	pr_global_struct->self = EDICT_TO_PROG (ent);
	PR_ExecuteProgram (pr_global_struct->PlayerPostThink);

	forceunderwater = !wasunderwater && ent->v.waterlevel >= 3;
	if (forceunderwater != ent->forcewater)
	{
		ent->forcewater = forceunderwater;
		ent->sendforcewater = true;
	}

done:
	if (retained_floor)
		ED_Release (retained_floor);
	ED_Release (ent);
}

//============================================================================

/*
=============
SV_Physics_Noclip

A moving object that doesn't obey physics
=============
*/
static void SV_Physics_Noclip (edict_t *ent)
{
	// regular thinking
	if (!SV_RunThink (ent, NULL))
		return;

	// stationary: the move below would be an exact no-op, skip the relink (and its BSP leaf walk)
	if (!ent->v.velocity[0] && !ent->v.velocity[1] && !ent->v.velocity[2] && !ent->v.avelocity[0] && !ent->v.avelocity[1] && !ent->v.avelocity[2])
		return;

	VectorMA (ent->v.angles, host_frametime, ent->v.avelocity, ent->v.angles);
	VectorMA (ent->v.origin, host_frametime, ent->v.velocity, ent->v.origin);

	SV_LinkEdict (ent, false);
}

/*
==============================================================================

TOSS / BOUNCE

==============================================================================
*/

/*
=============
SV_CheckWaterTransition

=============
*/
void SV_CheckWaterTransition (edict_t *ent)
{
	int cont;

	cont = SV_PointContents (ent->v.origin);

	if (!ent->v.watertype)
	{ // just spawned here
		ent->v.watertype = cont;
		ent->v.waterlevel = 1;
		return;
	}

	if (cont <= CONTENTS_WATER)
	{
		if (ent->v.watertype == CONTENTS_EMPTY)
		{ // just crossed into water
			SV_StartSound (ent, NULL, 0, "misc/h2ohit1.wav", 255, 1);
		}
		ent->v.watertype = cont;
		ent->v.waterlevel = 1;
	}
	else
	{
		if (ent->v.watertype != CONTENTS_EMPTY)
		{ // just crossed into water
			SV_StartSound (ent, NULL, 0, "misc/h2ohit1.wav", 255, 1);
		}
		ent->v.watertype = CONTENTS_EMPTY;
		ent->v.waterlevel = cont;
	}
}

/*
=============
SV_TossMove

Toss, bounce, and fly movement.  When onground, do nothing.
=============
*/
static void SV_TossMove (edict_t *ent, sv_pusher_mode_t mode)
{
	trace_t trace;
	vec3_t	end, move_velocity;
	float	backoff;

	// if onground, return without moving
	if (((int)ent->v.flags & FL_ONGROUND))
		return;

	SV_CheckVelocity (ent);

	// add gravity
	if (ent->v.movetype != MOVETYPE_FLY && ent->v.movetype != MOVETYPE_FLYMISSILE)
		SV_AddGravity (ent, move_velocity);
	else
		VectorCopy (ent->v.velocity, move_velocity);

	// move angles
	VectorMA (ent->v.angles, host_frametime, ent->v.avelocity, ent->v.angles);

	// move origin
	VectorMA (ent->v.origin, host_frametime, move_velocity, end);
	trace = SV_PushEntityTo (ent, end, mode);

	if (ent->free)
		return;

	if (trace.fraction == 1)
		return;

	if (ent->v.movetype == MOVETYPE_BOUNCE)
		backoff = 1.5;
	else
		backoff = 1;

	ClipVelocity (ent->v.velocity, trace.plane.normal, ent->v.velocity, backoff);

	// stop if on ground
	if (trace.plane.normal[2] > MIN_WALK_NORMAL)
	{
		if (ent->v.movetype != MOVETYPE_BOUNCE ||
			(sv_gameplayfix_bouncedownslopes.value ? DotProduct (trace.plane.normal, ent->v.velocity) : ent->v.velocity[2]) < 60)
		{
			ent->v.flags = (int)ent->v.flags | FL_ONGROUND;

			// SV_PushEntityTo() calls SV_LinkEdict (true) that could free trace.ent
			if (trace.ent && !trace.ent->free)
				ent->v.groundentity = EDICT_TO_PROG (trace.ent);

			VectorCopy (vec3_origin, ent->v.velocity);
			VectorCopy (vec3_origin, ent->v.avelocity);
		}
	}

	// check for in water
	SV_CheckWaterTransition (ent);
}

/*
===============================================================================

STEPPING MOVEMENT

===============================================================================
*/

/*
=============
SV_Physics_Step

Monsters freefall when they don't have a ground entity, otherwise
all movement is done with discrete steps.

This is also used for objects that have become still on the ground, but
will fall if the floor is pulled out from under them.
=============
*/
static void SV_Physics_Step (edict_t *ent)
{
	qboolean hitsound;
	vec3_t	 move_velocity;

	// freefall if not onground
	if (!((int)ent->v.flags & (FL_ONGROUND | FL_FLY | FL_SWIM)))
	{
		if (ent->v.velocity[2] < sv_gravity.value * -0.1)
			hitsound = true;
		else
			hitsound = false;

		SV_AddGravity (ent, move_velocity);
		SV_CheckVelocity (ent);
		// Gravity only changes Z. The checked horizontal velocity is shared.
		move_velocity[0] = ent->v.velocity[0];
		move_velocity[1] = ent->v.velocity[1];
		move_velocity[2] = SV_BoundVelocity (IS_NAN (move_velocity[2]) ? 0 : move_velocity[2]);
		SV_FlyMove (ent, host_frametime, move_velocity, NULL, NULL);
		SV_LinkEdict (ent, true);

		if (ent->free)
			return;

		if ((int)ent->v.flags & FL_ONGROUND) // just hit ground
		{
			if (hitsound)
				SV_StartSound (ent, NULL, 0, "demon/dland2.wav", 255, 1);
		}
	}

	// regular thinking
	if (SV_RunThink (ent, NULL))
		SV_CheckWaterTransition (ent);
}

//============================================================================

/*
================
SV_Physics

================
*/
void SV_Physics (void)
{
	int		 i;
	int		 entity_cap; // For sv_freezenonclients
	edict_t *ent;

	int physics_mode;
	if (qcvm->extglobals.physics_mode)
		physics_mode = *qcvm->extglobals.physics_mode;
	else
		physics_mode = (qcvm == &cl.qcvm) ? 0 : 2; // csqc doesn't run thinks by default. it was meant to simplify implementations, but we just force fields to
												   // match ssqc so its not that large a burden.

	// Zero denotes a slot that has never moved.
	if (physics_mode && ++qcvm->physics_frame == 0)
		++qcvm->physics_frame;

	if (!physics_mode)
	{
		qcvm->time += host_frametime;
		return;
	}
	else if (physics_mode == 1)
	{ // for dp compat. note that this violates MOVETYPE_PUSH.
		for (i = 0, ent = qcvm->edicts; i < qcvm->num_edicts; i++, ent = NEXT_EDICT (ent))
		{
			if (ent->free)
				continue;
			SV_RunThink (ent, NULL);
		}
		qcvm->time += host_frametime;
		return;
	}

	// let the progs know that a new frame has started
	if (pr_global_struct->StartFrame)
	{
		pr_global_struct->self = EDICT_TO_PROG (qcvm->edicts);
		pr_global_struct->other = EDICT_TO_PROG (qcvm->edicts);
		pr_global_struct->time = qcvm->time;
		PR_ExecuteProgram (pr_global_struct->StartFrame);
	}

	// SV_CheckAllEnts ();

	//
	// treat each object in turn
	//
	ent = qcvm->edicts;

	if (sv_freezenonclients.value && qcvm == &sv.qcvm)
		entity_cap = svs.maxclients + 1; // Only run physics on clients and the world
	else
		entity_cap = qcvm->num_edicts;

	// Resolve the movement settings once per tick, after StartFrame.
	const float		 elevators = sv_gameplayfix_elevators.value;
	sv_pusher_mode_t pusher_mode;
	if (elevators >= PUSHER_CONTACTS)
		pusher_mode = PUSHER_CONTACTS;
	else if (elevators >= PUSHER_NUDGE_ALL)
		pusher_mode = PUSHER_NUDGE_ALL;
	else
		pusher_mode = elevators ? PUSHER_NUDGE_CLIENTS : PUSHER_VANILLA;
	const qboolean fast_pushers = (sv_fastpushmove.value > 0.f);
	sv_analyticphysics_frame = (sv_analyticphysics.value > 0.f);

	if (fast_pushers)
		SV_BeginPushGrid (entity_cap, pusher_mode);

	for (i = 0; i < entity_cap; i++, ent = NEXT_EDICT (ent))
	{
		if (ent->free)
			continue;

		if (pr_global_struct->force_retouch)
		{
			SV_LinkEdict (ent, true); // force retouch even for stationary

			if (ent->free)
				continue;
		}

		if (i > 0 && i <= svs.maxclients && qcvm == &sv.qcvm)
			SV_Physics_Client (ent, i, pusher_mode);
		else
		{
			if (pusher_mode == PUSHER_CONTACTS)
				SV_UpdatePusherSupport (i, NULL);
			if (ent->v.movetype == MOVETYPE_PUSH)
				SV_Physics_Pusher (ent, entity_cap, pusher_mode);
			else if (ent->v.movetype == MOVETYPE_NONE)
				SV_RunThink (ent, NULL);
			else if (ent->v.movetype == MOVETYPE_NOCLIP)
				SV_Physics_Noclip (ent);
			else if (ent->v.movetype == MOVETYPE_STEP)
				SV_Physics_Step (ent);
			else if (
				ent->v.movetype == MOVETYPE_TOSS || ent->v.movetype == MOVETYPE_GIB || ent->v.movetype == MOVETYPE_BOUNCE || ent->v.movetype == MOVETYPE_FLY ||
				ent->v.movetype == MOVETYPE_FLYMISSILE)
			{
				if (SV_RunThink (ent, NULL))
					SV_TossMove (ent, pusher_mode);
			}
			else
				Host_EndGame ("SV_Physics: bad movetype %i", (int)ent->v.movetype);
		}

		// johnfitz -- PROTOCOL_FITZQUAKE
		// capture interval to nextthink here and send it to client for better
		// lerp timing; ~0.1 intervals match what the client assumes but thinks
		// fire quantized to server ticks, so the exact value still improves
		// lerp timing where the extra bytes are affordable
		ent->sendinterval = false;
		ent->sendinterval_default = false;
		if (!ent->free && ent->v.nextthink > qcvm->time &&
			(ent->v.movetype == MOVETYPE_STEP || ent->v.movetype == MOVETYPE_WALK || ent->v.frame != ent->oldframe))
		{
			int j = Q_rint ((ent->v.nextthink - ent->oldthinktime) * 255);
			if (j == 25 || j == 26)
				ent->sendinterval_default = true;
			else if (j >= 0 && j < 256)
				ent->sendinterval = true;
		}
		// johnfitz
	}

	if (pr_global_struct->force_retouch)
		pr_global_struct->force_retouch--;

	if (!(sv_freezenonclients.value && qcvm == &sv.qcvm))
		qcvm->time += host_frametime;

	if (fast_pushers)
		SV_EndPushGrid ();
}
