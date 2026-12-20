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
// Contact-based pusher movement (sv_gameplayfix_elevators 3).
// A rider receives the translation of its support once, without changing
// its velocity. A QuakeC callback can end that support at any time.

#include "quakedef.h"
#include "pushers.h"

// Ordinary contact tolerance for a floor trace.
#define PUSH_CONTACT_EPSILON (2 * DIST_EPSILON)
// deliberately wider than the attach epsilon: contact must clear decisively
// before a carried entity is released, or rounding makes riders chatter
#define PUSH_RELEASE_EPSILON 1.0f

static qboolean SV_WalkableFloor (const trace_t *trace)
{
	return !trace->startsolid && trace->fraction < 1 && trace->plane.normal[2] > MIN_WALK_NORMAL;
}

// A saved origin can be slightly inside a named floor. Probe from
// above that overlap without extending the downward attachment range.
static qboolean SV_TraceFloor (edict_t *ent, edict_t *floor, const vec3_t floor_origin, float probe_distance, trace_t *trace)
{
	// During a push a touch can require rechecking the original brush.
	for (int i = 0; i < 2; i++)
	{
		const float delta = floor_origin[i] - floor->v.origin[i];
		if (ent->v.absmin[i] >= floor->v.absmax[i] + delta || ent->v.absmax[i] <= floor->v.absmin[i] + delta)
			return false;
	}
	const float dz = floor_origin[2] - floor->v.origin[2];
	if (ent->v.absmin[2] > floor->v.absmax[2] + dz + probe_distance || ent->v.absmax[2] < floor->v.absmin[2] + dz - PUSH_CONTACT_EPSILON)
		return false;

	vec3_t start, end;
	VectorCopy (ent->v.origin, start);
	const qboolean named = ent->v.groundentity == EDICT_TO_PROG (floor) && ent->v.velocity[2] <= 0;
	start[2] += named ? PUSH_RELEASE_EPSILON : PUSH_CONTACT_EPSILON;
	VectorCopy (ent->v.origin, end);
	end[2] -= probe_distance;
	*trace = SV_ClipMoveToEntityAtOrigin (floor, floor_origin, start, ent->v.mins, ent->v.maxs, end, CONTENTMASK_ANYSOLID);

	return SV_WalkableFloor (trace);
}

static void SV_SetPusherSupport (edict_t *ent, edict_t *pusher, edict_t *floor)
{
	sv_pusher_support_t *support = &ED_Physics (ent)->support;
	support->frame = qcvm->physics_frame;
	support->pusher = pusher->edict_num;
	support->floor = floor->edict_num;
}

static qboolean SV_MovetypeUsesGroundFlag (edict_t *ent)
{
	return ent->v.movetype == MOVETYPE_WALK || ent->v.movetype == MOVETYPE_STEP || ent->v.movetype == MOVETYPE_TOSS || ent->v.movetype == MOVETYPE_GIB;
}

qboolean SV_SolidFloor (edict_t *ent)
{
	return ent && !ent->free && (ent->v.solid == SOLID_SLIDEBOX || ent->v.solid == SOLID_BBOX || SV_IsSupportPusher (ent));
}

static qboolean SV_EntityClaimsPusherSupport (edict_t *ent, const sv_pusher_support_t *support)
{
	const int	   ground = ent->v.groundentity;
	const qboolean uses_flag = SV_MovetypeUsesGroundFlag (ent);
	if (!ground)
		return !uses_flag;
	if (uses_flag && !((int)ent->v.flags & FL_ONGROUND))
		return false;
	// Compare identities even if the floor was just removed by a touch.
	return ground == support->floor * qcvm->edict_size || ground == support->pusher * qcvm->edict_size;
}

static qboolean SV_SupportsRider (edict_t *ent, edict_t *floor, const vec3_t origin)
{
	const sv_pusher_support_t *support = &ED_Physics (ent)->support;
	if (!SV_SolidFloor (floor))
		return false;

	// A jumping player or pouncing monster can still touch both sides of
	// a seam. Neither section should reclaim it after QuakeC let go.
	if (!((int)ent->v.flags & FL_ONGROUND))
	{
		if (SV_MovetypeUsesGroundFlag (ent) && (support->pusher || ent->v.velocity[2] > 0))
			return false;
		if (ent->v.movetype == MOVETYPE_WALK && ent->v.groundentity != EDICT_TO_PROG (floor))
			return false;
	}

	// If QuakeC replaced a confirmed ground, only the new floor may
	// carry the rider. This applies to every section touching a seam.
	if (support->floor && ent->v.groundentity != EDICT_TO_PROG (floor) && !SV_EntityClaimsPusherSupport (ent, support))
		return false;

	// Allow a little drift only for established rides.
	const qboolean recent = support->floor == floor->edict_num && qcvm->physics_frame - support->frame <= 1;
	trace_t		   trace;
	return SV_TraceFloor (ent, floor, origin, recent ? PUSH_RELEASE_EPSILON : PUSH_CONTACT_EPSILON, &trace);
}

qboolean SV_TraceOverlappingFloor (edict_t *ent, trace_t *trace)
{
	edict_t *ground = SV_GroundEntity (ent);
	return SV_SolidFloor (ground) && SV_TraceFloor (ent, ground, ground->v.origin, 0, trace);
}

qboolean SV_PushersMoveTogether (edict_t *a, edict_t *b)
{
	if (!SV_IsSupportPusher (a) || !SV_IsSupportPusher (b) || !VectorCompare (a->v.velocity, b->v.velocity) || VectorCompare (a->v.velocity, vec3_origin))
		return false;
	// A due think can shorten just one section's move.
	const float movetime = SV_PusherMoveTimeThisFrame (a);
	return movetime > 0 && movetime == SV_PusherMoveTimeThisFrame (b);
}

qboolean SV_PusherLeads (edict_t *front, edict_t *back)
{
	if (!SV_PushersMoveTogether (back, front) || front->v.skin < 0 || back->v.skin < 0)
		return false;
	if (fabsf (front->v.absmax[2] - back->v.absmax[2]) > STEPSIZE)
		return false;

	// Adjacent brush bounds include one unit of link padding on each
	// side. BSP submodel bounds can include another unit per side.
	for (int i = 0; i < 2; ++i)
	{
		const int side = 1 - i;
		if (!back->v.velocity[i] || front->v.absmin[side] >= back->v.absmax[side] - 2 || front->v.absmax[side] <= back->v.absmin[side] + 2)
			continue;
		const float overlap = back->v.velocity[i] > 0 ? back->v.absmax[i] - front->v.absmin[i] : front->v.absmax[i] - back->v.absmin[i];
		if (overlap >= 2 - PUSH_CONTACT_EPSILON && overlap <= 4 + PUSH_CONTACT_EPSILON)
			return true;
	}
	return false;
}

static qboolean SV_MovingFloor (const sv_pusher_support_t *support, edict_t *floor)
{
	// Keep the last moving frame through a stop.
	if (support->floor && support->frame + 1 == qcvm->physics_frame)
		return true;
	return SV_IsPushable (floor) || (!VectorCompare (floor->v.velocity, vec3_origin) && SV_PusherMoveTimeThisFrame (floor) > 0);
}

// QuakeC can replace the ground or use its flags for scripted movement.
// Only revoke a ground that the engine previously confirmed.
void SV_UpdatePusherSupport (int num, sv_client_move_frame_t *client)
{
	edict_t				*ent = EDICT_NUM_NO_CHECK (num);
	sv_pusher_support_t *support = &qcvm->physics[num].support;
	if (support->floor && !SV_EntityClaimsPusherSupport (ent, support))
		support->floor = support->pusher = 0;

	const qboolean riding = support->floor != 0;
	const qboolean grounded = (int)ent->v.flags & FL_ONGROUND;
	if (!riding && (!grounded || !ent->v.groundentity))
		return;

	edict_t *floor = riding ? EDICT_NUM (support->floor) : SV_GroundEntity (ent);
	if (SV_SolidFloor (floor))
	{
		// Walking and new rides share the same tight contact test.
		const qboolean walk = client && grounded && SV_MovingFloor (support, floor);
		const qboolean adopt = !riding && SV_IsSupportPusher (floor) && SV_MovetypeUsesGroundFlag (ent);
		trace_t		   trace;
		if ((walk || adopt) && SV_TraceFloor (ent, floor, floor->v.origin, PUSH_CONTACT_EPSILON, &trace))
		{
			if (walk)
			{
				client->floor = floor;
				client->groundentity = ent->v.groundentity;
			}
			if (adopt)
				SV_SetPusherSupport (ent, floor, floor);
			return;
		}
		if (riding && SV_TraceFloor (ent, floor, floor->v.origin, PUSH_RELEASE_EPSILON, &trace))
			return;
	}
	if (riding)
	{
		support->floor = support->pusher = 0;
		ent->v.flags = (int)ent->v.flags & ~FL_ONGROUND;
		ent->v.groundentity = 0;
	}
}

void SV_UpdateClientMoveFrameAfterQC (edict_t *ent, sv_client_move_frame_t *move_frame)
{
	edict_t *floor = move_frame->floor;
	trace_t	 trace;

	if (!floor)
		return;

	// Never overwrite a replacement ground or another movement type's state.
	if (ent->v.movetype != MOVETYPE_WALK || ent->v.groundentity != move_frame->groundentity)
	{
		move_frame->floor = NULL;
		return;
	}

	// Both setorigin and setsize can break contact without changing the flags.
	if (((int)ent->v.flags & FL_ONGROUND) && SV_SolidFloor (floor) && SV_TraceFloor (ent, floor, floor->v.origin, PUSH_RELEASE_EPSILON, &trace))
	{
		VectorCopy (trace.plane.normal, move_frame->support_normal);
		move_frame->settled = ent->v.groundentity == EDICT_TO_PROG (floor) && VectorCompare (trace.endpos, ent->v.origin);
		return;
	}

	move_frame->floor = NULL;
	if (!((int)ent->v.flags & FL_ONGROUND))
		move_frame->released_floor = floor;
	ent->v.flags = (int)ent->v.flags & ~FL_ONGROUND;
	ent->v.groundentity = 0;
}

static trace_t SV_TraceDown (edict_t *ent, float distance)
{
	vec3_t end;
	VectorCopy (ent->v.origin, end);
	end[2] -= distance;
	return SV_Move (ent->v.origin, ent->v.mins, ent->v.maxs, end, MOVE_NORMAL, ent);
}

static void SV_LandClient (edict_t *ent, edict_t *floor)
{
	ent->v.flags = (int)ent->v.flags | FL_ONGROUND;
	ent->v.groundentity = EDICT_TO_PROG (floor);
	ent->v.velocity[2] = 0;
}

void SV_GroundClientOnFloor (edict_t *ent, const sv_client_move_frame_t *frame)
{
	edict_t *floor = frame->floor;
	trace_t	 trace;
	if (!SV_SolidFloor (floor))
		return;
	if (!SV_TraceFloor (ent, floor, floor->v.origin, STEPSIZE, &trace))
	{
		// Walking off one section may leave another underfoot.
		trace = SV_TraceDown (ent, STEPSIZE);
		if (!SV_WalkableFloor (&trace) || !SV_PushersMoveTogether (floor, trace.ent))
			return;
	}

	VectorCopy (trace.endpos, ent->v.origin);
	SV_LinkEdict (ent, false);
	SV_LandClient (ent, trace.ent);
}

// At low gravity a whole tick of free fall can be shorter than the gap
// left by collision clipping. Only recover contact after the actual walk,
// while closing on the same floor, and never use the stair snap distance.
void SV_CheckReleasedFloor (edict_t *ent, edict_t *floor, const vec3_t move_velocity)
{
	if (ent->v.movetype != MOVETYPE_WALK || ((int)ent->v.flags & FL_ONGROUND) || ent->v.groundentity)
		return;
	if (move_velocity[2] >= 0 || ent->v.velocity[2] >= 0 || -move_velocity[2] * host_frametime > DIST_EPSILON)
		return;
	if (!SV_SolidFloor (floor))
		return;

	const trace_t trace = SV_TraceDown (ent, DIST_EPSILON);
	if (!SV_WalkableFloor (&trace) || trace.ent != floor)
		return;
	vec3_t relative;
	VectorSubtract (move_velocity, floor->v.velocity, relative);
	if (DotProduct (relative, trace.plane.normal) < 0)
		SV_LandClient (ent, floor);
}

// A contact with a floor carries the body. A contact without a floor
// is a direct hit by the brush. Stacked riders follow their floors in
// the queue so each floor moves before its riders.
typedef struct sv_contact_s
{
	edict_t *ent, *floor;
	vec3_t	 origin, mins, maxs;
	float	 movetype;
	int		 groundentity, onground;
} sv_contact_t;

// At most one destination overlap and one floor contact per edict.
// As in the grid, validate the index against this queue instead of clearing
// it on every edict between pushes.
_Static_assert (2 * MAX_EDICTS <= UINT16_MAX, "push_contact must index the entire queue");
static sv_contact_t *push_contacts; // scratch queue reused across pushes

static void SV_SaveContact (sv_contact_t *contact, edict_t *floor)
{
	edict_t *ent = contact->ent;
	contact->floor = floor;
	VectorCopy (ent->v.origin, contact->origin);
	VectorCopy (ent->v.mins, contact->mins);
	VectorCopy (ent->v.maxs, contact->maxs);
	contact->movetype = ent->v.movetype;
	contact->groundentity = ent->v.groundentity;
	contact->onground = (int)ent->v.flags & FL_ONGROUND;
}

static void SV_AddContact (edict_t *ent, edict_t *floor)
{
	sv_contact_t contact = {.ent = ent};
	SV_SaveContact (&contact, floor);
	ED_Physics (ent)->push_contact = (uint16_t)VEC_SIZE (push_contacts);
	VEC_PUSH (push_contacts, contact);
}

static qboolean SV_ContactChanged (const sv_contact_t *contact)
{
	const edict_t *ent = contact->ent;
	return !VectorCompare (ent->v.origin, contact->origin) || !VectorCompare (ent->v.mins, contact->mins) || !VectorCompare (ent->v.maxs, contact->maxs) ||
		   ent->v.movetype != contact->movetype || ent->v.groundentity != contact->groundentity || ((int)ent->v.flags & FL_ONGROUND) != contact->onground;
}

static const sv_contact_t *SV_RiderContact (const sv_contact_t *contacts, edict_t *ent)
{
	const int i = ED_Physics (ent)->push_contact;
	return i < (int)VEC_SIZE (contacts) && contacts[i].ent == ent && contacts[i].floor ? &contacts[i] : NULL;
}

static qboolean SV_IsPusherRider (const sv_contact_t *contacts, edict_t *ent)
{
	const sv_contact_t *contact = SV_RiderContact (contacts, ent);
	return contact && !ent->free && !SV_ContactChanged (contact);
}

qboolean SV_IgnorePusherRider (const sv_ignore_edicts_t *ignore, edict_t *ent)
{
	if (ignore->pending_only && ED_Physics (ent)->support.carry_frame == qcvm->physics_frame)
		return false;
	return SV_IsPusherRider (ignore->riders, ent);
}

// Never attach a rider that was released by a touch during this push.
static qboolean SV_Released (const sv_contact_t *contact)
{
	const edict_t *ent = contact->ent;
	return (contact->onground && !((int)ent->v.flags & FL_ONGROUND)) ||
		   (contact->groundentity != ent->v.groundentity && SV_GroundEntity (contact->ent) != contact->floor);
}

// Only one floor can carry a body per tick. Prefer an existing floor
// while it still supports the body, even if that floor is stationary.
// Other brushes can still displace the body by actually hitting it.
static qboolean SV_CanCarry (edict_t *ent, edict_t *floor)
{
	const sv_pusher_support_t *support = &ED_Physics (ent)->support;
	if (support->carry_frame == qcvm->physics_frame || !SV_SupportsRider (ent, floor, floor->v.origin))
		return false;
	edict_t *owner = support->floor && SV_EntityClaimsPusherSupport (ent, support) ? EDICT_NUM (support->floor) : SV_GroundEntity (ent);
	if (owner == floor || !SV_SolidFloor (owner))
		return true;
	// On a rising split lift, the first section will already be pushing
	// the rider up by the time the named section moves.
	if (floor->v.velocity[2] > 0 && SV_PushersMoveTogether (floor, owner))
		return true;
	trace_t trace;
	return !SV_TraceFloor (ent, owner, owner->v.origin, PUSH_CONTACT_EPSILON, &trace);
}

// Follow the actual supporting surfaces from the brush upwards. No
// recursion through entities, fixed stack depth or dependence on QC links.
static void SV_GatherStackedRiders (edict_t **nearby)
{
	for (int i = 0; i < (int)VEC_SIZE (push_contacts); ++i)
	{
		// No callbacks run while gathering. Hold each entry from here
		// through rollback, once we know the brush will actually move.
		edict_t *floor = push_contacts[i].ent;
		ED_Retain (floor);
		if (!push_contacts[i].floor || !SV_SolidFloor (floor))
			continue;
		vec3_t mins;
		VectorCopy (floor->v.absmin, mins);
		mins[2] = floor->v.absmax[2] - 2 - PUSH_RELEASE_EPSILON;
		const int n = SV_GatherFloorCandidates (mins, floor->v.absmax, nearby);

		// Only sort new contacts on this face, in the same order for
		// both spatial indexes. A crowded cell can contain the whole stack.
		int count = 0;
		for (int j = 0; j < n; ++j)
		{
			edict_t *ent = nearby[j];
			if (ent->free || ent->v.solid == SOLID_NOT || !SV_IsPushable (ent) || !SV_PusherBoundsOverlapEntity (ent, mins, floor->v.absmax))
				continue;
			if (!SV_RiderContact (push_contacts, ent) && SV_CanCarry (ent, floor))
				nearby[count++] = ent;
		}
		SV_OrderPushCandidates (nearby, count);
		for (int j = 0; j < count; ++j)
			SV_AddContact (nearby[j], floor);
	}
}

// Use the active brush alone. A world position test can report an unrelated
// obstacle while the brush is still at its starting position.
static qboolean SV_PusherHits (const sv_push_t *push, edict_t *ent, const vec3_t origin)
{
	return SV_PusherBoundsOverlapEntity (ent, push->mins, push->maxs) && SV_PusherContains (push->pusher, origin, ent);
}

// Build the contact queue without moving anything or running QuakeC.
// A leading section defers the push before any edicts are retained.
edict_t *SV_PlanPushContacts (sv_push_t *push, edict_t **nearby, edict_t *root, int entity_cap)
{
	edict_t		  *pusher = push->pusher;
	const qboolean lateral = SV_HasLateralMotion (pusher);
	VEC_CLEAR (push_contacts);
	for (int i = 0; i < push->count; ++i)
	{
		edict_t *ent = SV_PushCandidate (push, i);
		if (ent->free)
			continue;
		if (!SV_IsPushable (ent))
		{
			if (lateral && ent > root && ent->edict_num < entity_cap && ED_Physics (ent)->push_frame != qcvm->physics_frame && SV_PusherLeads (ent, pusher))
				return ent;
			continue;
		}

		if (SV_CanCarry (ent, pusher))
			SV_AddContact (ent, pusher);
		else if (SV_PusherHits (push, ent, push->end))
			SV_AddContact (ent, NULL);
	}

	// The initial candidate list is consumed. Reuse it for each floor.
	SV_GatherStackedRiders (nearby);
	push->contacts = push_contacts;
	push->count = (int)VEC_SIZE (push_contacts);
	return NULL;
}

edict_t *SV_RevalidateContact (const sv_push_t *push, int index, qboolean *riding)
{
	sv_contact_t *contact = &push->contacts[index];
	edict_t		 *ent = contact->ent, *floor = contact->floor;
	// A later floor contact supersedes an earlier destination overlap.
	if (ED_Physics (ent)->push_contact != index || ent->free || !SV_IsPushable (ent))
		return NULL;

	// If a touch changed either body, only a direct rider can still
	// qualify at the brush's old position. Otherwise check for a hit.
	const qboolean stacked = floor && floor != push->pusher;
	if (SV_ContactChanged (contact) || (stacked && (!SV_SolidFloor (floor) || !SV_IsPusherRider (push->contacts, floor))))
	{
		if (floor != push->pusher || SV_Released (contact) || !SV_SupportsRider (ent, floor, push->start))
			floor = NULL;
		SV_SaveContact (contact, floor);
		if (!floor && !SV_PusherHits (push, ent, push->pusher->v.origin))
			return NULL;
	}
	*riding = floor != NULL;
	return ent;
}

// A descending section can leave a second floor under the rider.
// Defer to that floor before committing even a partial sweep or touch.
qboolean SV_BeginCarry (edict_t *ent, const trace_t *sweep)
{
	trace_t trace;
	if (SV_WalkableFloor (sweep) && SV_IsSupportPusher (sweep->ent) && SV_TraceFloor (ent, sweep->ent, sweep->ent->v.origin, PUSH_CONTACT_EPSILON, &trace))
		return false;
	ED_Physics (ent)->support.carry_frame = qcvm->physics_frame;
	return true;
}

// Correct only the floor overlap. The *resulting* position must also
// clear the world and non-riders, including a ceiling above the rider.
static qboolean SV_SettlePusherRider (edict_t *ent, const sv_push_t *push)
{
	const sv_ignore_edicts_t riders = {.riders = push->contacts, .pending_only = true};
	edict_t					*pusher = push->pusher;
	trace_t					 floor;
	if (ent->v.mins[0] == ent->v.maxs[0] || !SV_TraceFloor (ent, pusher, pusher->v.origin, 0, &floor))
		return false;
	if (SV_MoveWithEdictIgnoreMask (floor.endpos, ent->v.mins, ent->v.maxs, floor.endpos, MOVE_NORMAL, ent, &riders).startsolid)
		return false;

	VectorCopy (floor.endpos, ent->v.origin);
	SV_LinkEdict (ent, false);
	return true;
}

// Confirm support only after a committed sweep. A touch can release
// the rider without allowing another floor to carry it this tick.
edict_t *SV_FinishCarry (const sv_push_t *push, int index, edict_t *block)
{
	sv_contact_t *contact = &push->contacts[index];
	edict_t		 *ent = contact->ent;
	edict_t		 *floor = contact->floor;
	edict_t		 *pusher = push->pusher;
	if (block && (block != pusher || !SV_SettlePusherRider (ent, push)))
		return block;

	if (ED_Physics (ent)->support.carry_frame != qcvm->physics_frame || SV_Released (contact) || !SV_SupportsRider (ent, floor, floor->v.origin))
	{
		contact->floor = NULL;
		return NULL;
	}
	SV_SetPusherSupport (ent, pusher, floor);
	if (SV_MovetypeUsesGroundFlag (ent))
	{
		ent->v.flags = (int)ent->v.flags | FL_ONGROUND;
		if (ent->v.groundentity != EDICT_TO_PROG (pusher))
			ent->v.groundentity = EDICT_TO_PROG (floor);
	}
	SV_SaveContact (contact, floor);
	return NULL;
}

void SV_ReleasePushContacts (const sv_push_t *push)
{
	for (int i = push->count - 1; i >= 0; --i)
		ED_Release (push->contacts[i].ent);
}
