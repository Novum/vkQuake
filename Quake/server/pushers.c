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
// MOVETYPE_PUSH scheduling, movement and rollback.
// SV_PushMove plans one brush. SV_ExecutePush applies that plan in order.

#include "quakedef.h"
#include "pushers.h"

cvar_t sv_gameplayfix_elevators = {"sv_gameplayfix_elevators", "3", CVAR_NONE};

double sv_speeds_pusher_ms;
int	   sv_speeds_pushers;

typedef struct
{
	edict_t			   *ent;
	vec3_t				origin;
	int					onground, groundentity;
	sv_pusher_support_t support;
} sv_pushed_t;

static void SV_UndoPush (const sv_pushed_t *saved, qboolean retouch)
{
	edict_t *ent = saved->ent;
	if (ent->free)
		return;
	VectorCopy (saved->origin, ent->v.origin);
	ent->v.flags = ((int)ent->v.flags & ~FL_ONGROUND) | saved->onground;
	ent->v.groundentity = saved->groundentity;
	ED_Physics (ent)->support = saved->support;
	SV_LinkEdict (ent, retouch);
}

// Both paths use the same sweep. Only bodies carried together may
// temporarily ignore one another. Touches can free either participant.
static edict_t *SV_PushBody (const sv_push_t *push, edict_t *ent, sv_pushed_t *saved, qboolean carried, sv_pusher_mode_t mode)
{
	edict_t *pusher = push->pusher;

	// QuakeC may change a pending body. Only snapshot it when it moves.
	saved->ent = ent;
	VectorCopy (ent->v.origin, saved->origin);
	saved->onground = (int)ent->v.flags & FL_ONGROUND;
	saved->groundentity = ent->v.groundentity;
	saved->support = ED_Physics (ent)->support;

	if (!carried && ent->v.movetype != MOVETYPE_WALK)
	{
		ent->v.flags = (int)ent->v.flags & ~FL_ONGROUND;
		if (mode != PUSHER_CONTACTS)
			saved->onground = 0; // Legacy rollback saved the already cleared flag.
	}

	// Non-solid pushers in end.bsp advance without displacing bodies.
	if (pusher->v.solid != SOLID_BSP && pusher->v.solid != SOLID_BBOX && pusher->v.solid != SOLID_SLIDEBOX)
		return NULL;

	vec3_t dest;
	VectorAdd (ent->v.origin, push->move, dest);
	sv_ignore_edicts_t ignore = {.pusher = pusher, .riders = carried ? push->contacts : NULL};
	const trace_t	   trace = SV_TracePush (ent, dest, &ignore, mode);

	// A downward sweep can defer to a second floor. Otherwise claim
	// the carry before any touch can change the rider's ground.
	if (!carried || SV_BeginCarry (ent, &trace))
		SV_ApplyPushTrace (ent, &trace);
	if (pusher->free || ent->free)
		return NULL;

	// Sweeps can cross a fellow rider's starting or ending position.
	// Final positions must clear every rider that already moved.
	ignore.pending_only = true;
	// Forced contents (water) can push without obstructing.
	if (pusher->v.skin >= 0)
	{
		ignore.pusher = NULL;
		if (carried && !VectorCompare (ent->v.origin, dest))
			ignore.riders = NULL;
	}
	return SV_TestEntityPositionWithIgnoreMask (ent, &ignore);
}

static qboolean SV_BlocksPush (edict_t *ent, sv_pusher_mode_t mode)
{
	// Points never block. Contact mode preserves a squeezed pickup's bounds.
	if (ent->v.mins[0] == ent->v.maxs[0] || (mode == PUSHER_CONTACTS && ent->v.solid == SOLID_TRIGGER))
		return false;
	if (ent->v.solid != SOLID_NOT && ent->v.solid != SOLID_TRIGGER)
		return true;
	// Legacy modes flatten squeezed pickups along with corpses.
	ent->v.mins[0] = ent->v.mins[1] = 0;
	VectorCopy (ent->v.mins, ent->v.maxs);
	return false;
}

static void SV_RollbackPush (const sv_push_t *push, const sv_pushed_t *moved, int count, sv_pusher_mode_t mode)
{
	edict_t *pusher = push->pusher;
	edict_t *blocker = moved[count - 1].ent;
	// Legacy Quake retouches the blocker while the brush is still advanced.
	if (mode != PUSHER_CONTACTS)
	{
		VectorCopy (moved[count - 1].origin, blocker->v.origin);
		SV_LinkEdict (blocker, true);
	}
	if (!pusher->free)
	{
		VectorCopy (push->start, pusher->v.origin);
		pusher->v.ltime = mode == PUSHER_CONTACTS ? ED_Physics (pusher)->push_oldltime : pusher->v.ltime - push->movetime;
		SV_LinkEdict (pusher, false);
	}

	// Only contact mode restores all riders before QuakeC runs.
	if (mode == PUSHER_CONTACTS)
		for (int i = 0; i < count; ++i)
			SV_UndoPush (&moved[i], i == count - 1);
	if (!pusher->free && !blocker->free && pusher->v.blocked)
	{
		pr_global_struct->self = EDICT_TO_PROG (pusher);
		pr_global_struct->other = EDICT_TO_PROG (blocker);
		PR_ExecuteProgram (pusher->v.blocked);
	}
	if (mode != PUSHER_CONTACTS)
		for (int i = 0; i < count; ++i)
			SV_UndoPush (&moved[i], false);
}

// Modes 0-2 test the live world in edict order, including changes made by
// preceding QuakeC touches. Only retain bodies that will actually move.
static edict_t *SV_SelectLegacyCandidate (const sv_push_t *push, int index, qboolean *riding)
{
	edict_t *pusher = push->pusher;
	edict_t *ent = SV_PushCandidate (push, index);
	if (ent->free || !SV_IsPushable (ent))
		return NULL;

	*riding = ((int)ent->v.flags & FL_ONGROUND) && ent->v.groundentity == EDICT_TO_PROG (pusher);
	if (!*riding)
	{
		if (!SV_PusherBoundsOverlapEntity (ent, push->mins, push->maxs))
			return NULL;
		const qboolean hit = pusher->v.skin < 0 ? SV_PusherContains (pusher, pusher->v.origin, ent) : SV_TestEntityPosition (ent) != NULL;
		if (!hit)
			return NULL;
	}
	ED_Retain (ent);
	return ent;
}

static qboolean SV_TryLegacyNudge (edict_t *ent, sv_pusher_mode_t mode)
{
	if (mode == PUSHER_NUDGE_ALL || (mode == PUSHER_NUDGE_CLIENTS && ent->edict_num <= svs.maxclients))
	{
		ent->v.origin[2] += DIST_EPSILON;
		return !SV_TestEntityPosition (ent);
	}
	return false;
}

// Move the brush, then each body in order. A touch may change the next
// body, so check it and save its undo state only when its turn arrives.
static void SV_ExecutePush (const sv_push_t *push, sv_pusher_mode_t mode)
{
	edict_t *pusher = push->pusher;
	TEMP_ALLOC (sv_pushed_t, moved, push->count);
	int num_moved = 0;
	VectorCopy (push->end, pusher->v.origin);
	pusher->v.ltime += push->movetime;
	SV_LinkEdict (pusher, false);

	for (int i = 0; i < push->count && !pusher->free; ++i)
	{
		qboolean riding;
		edict_t *ent = mode == PUSHER_CONTACTS ? SV_RevalidateContact (push, i, &riding) : SV_SelectLegacyCandidate (push, i, &riding);
		if (!ent)
			continue;

		const qboolean carried = riding && mode == PUSHER_CONTACTS;
		edict_t		  *block = SV_PushBody (push, ent, &moved[num_moved++], carried, mode);
		if (carried && !ent->free && !pusher->free)
			block = SV_FinishCarry (push, i, block);

		if (!block || !SV_BlocksPush (ent, mode))
			continue;
		if (riding && block == pusher && SV_TryLegacyNudge (ent, mode))
			continue;

		SV_RollbackPush (push, moved, num_moved, mode);
		break;
	}

	// The plan holds every contact through rollback. Legacy modes
	// retain only the bodies that moved.
	if (mode == PUSHER_CONTACTS)
		SV_ReleasePushContacts (push);
	else
		for (int i = num_moved - 1; i >= 0; --i)
			ED_Release (moved[i].ent);
	TEMP_FREE (moved);
}

// Plan against the original positions. If a leading section must move
// first, the caller will retry this brush against the updated world.
static edict_t *SV_PushMove (edict_t *pusher, float movetime, edict_t *root, int entity_cap, sv_pusher_mode_t mode)
{
	if (VectorCompare (pusher->v.velocity, vec3_origin))
	{
		pusher->v.ltime += movetime;
		return NULL;
	}

	sv_push_t push = {.pusher = pusher, .movetime = movetime};
	VectorCopy (pusher->v.origin, push.start);
	VectorScale (pusher->v.velocity, movetime, push.move);
	VectorAdd (push.start, push.move, push.end);

	static edict_t *nearby[MAX_EDICTS];
	SV_GatherPushCandidates (&push, nearby, mode);
	if (mode == PUSHER_CONTACTS)
	{
		edict_t *front = SV_PlanPushContacts (&push, nearby, root, entity_cap);
		if (front)
			return front;
	}

	SV_ExecutePush (&push, mode);
	return NULL;
}

// Translate adjacent sections front to back so a step cannot crush a
// passenger against a rider on the next section. A frame stamp prevents
// cycles and leaves each scheduled think in its original edict slot.
static float SV_MovePusherSections (edict_t *root, int entity_cap, sv_pusher_mode_t mode)
{
	float	 thinktime = 0;
	edict_t *part = root;
	ED_Retain (root);
	ED_Physics (root)->push_frame = qcvm->physics_frame;
	while (part)
	{
		sv_physics_state_t *state = ED_Physics (part);
		edict_t			   *back = part == root ? NULL : EDICT_NUM (state->push_parent);
		// A touch on the leading section can change either brush.
		if (part->free || part->v.movetype != MOVETYPE_PUSH || (back && !SV_PusherLeads (part, back)))
			state->push_frame = 0;
		else
		{
			thinktime = part->v.nextthink;
			state->push_oldltime = part->v.ltime;
			const float movetime = SV_PusherMoveTimeThisFrame (part);
			edict_t	   *front = movetime ? SV_PushMove (part, movetime, root, entity_cap, mode) : NULL;
			if (front)
			{
				ED_Retain (front);
				sv_physics_state_t *next = ED_Physics (front);
				next->push_frame = qcvm->physics_frame;
				next->push_parent = part->edict_num;
				part = front;
				continue;
			}
		}
		ED_Release (part);
		part = back;
	}
	return thinktime;
}

/*
================
SV_Physics_Pusher

================
*/
void SV_Physics_Pusher (edict_t *ent, int entity_cap, sv_pusher_mode_t mode)
{
	const sv_physics_state_t *state = ED_Physics (ent);
	const qboolean			  moved = state->push_frame == qcvm->physics_frame;
	if (!moved && ent->v.nextthink <= ent->v.ltime)
		return;

	const qboolean timing = sv_speeds.value && qcvm == &sv.qcvm;
	const double   push_start = timing ? Sys_DoubleTime () : 0;
	const float	   thinktime = moved ? ent->v.nextthink : SV_MovePusherSections (ent, entity_cap, mode);
	if (ent->free || ent->v.movetype != MOVETYPE_PUSH)
		return;
	if (thinktime > state->push_oldltime && thinktime <= ent->v.ltime)
	{
		ent->v.nextthink = 0;
		pr_global_struct->time = qcvm->time;
		pr_global_struct->self = EDICT_TO_PROG (ent);
		pr_global_struct->other = EDICT_TO_PROG (qcvm->edicts);
		ED_Retain (ent);
		PR_ExecuteProgram (ent->v.think);
		ED_Release (ent);
	}

	if (timing)
	{
		sv_speeds_pusher_ms += (Sys_DoubleTime () - push_start) * 1000.0;
		sv_speeds_pushers++;
	}
}
