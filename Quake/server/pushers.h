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
#pragma once

// Private interface for server movement, pushers and their contacts.

extern cvar_t sv_speeds, sv_gameplayfix_elevators;

// sv_gameplayfix_elevators
typedef enum
{
	PUSHER_VANILLA = 0,
	PUSHER_NUDGE_CLIENTS = 1,
	PUSHER_NUDGE_ALL = 2,
	PUSHER_CONTACTS = 3
} sv_pusher_mode_t;

#define MIN_WALK_NORMAL 0.7f
#define STEPSIZE		18

// Private C-side movement frame for pusher support. QuakeC still observes the
// normal FL_ONGROUND, groundentity, origin and velocity contract.
typedef struct
{
	edict_t *floor, *released_floor;
	vec3_t	 support_normal;
	int		 groundentity;
	qboolean settled;
} sv_client_move_frame_t;

// A fixed sweep over count bodies. Contact mode replaces the initial
// candidates with its ordered plan before the brush moves.
typedef struct
{
	edict_t	 *pusher;
	edict_t **candidates; // NULL selects edict order without the grid
	int		  count;
	vec3_t	  start, end, move, mins, maxs;
	float	  movetime;

	struct sv_contact_s *contacts;
} sv_push_t;

static inline edict_t *SV_PushCandidate (const sv_push_t *push, int i)
{
	return push->candidates ? push->candidates[i] : EDICT_NUM (i + 1);
}

// QuakeC stores ground as a byte offset. Check it before following it,
// even for scripted ground that does not represent a physical contact.
static inline edict_t *SV_GroundEntity (const edict_t *ent)
{
	const int ground = ent->v.groundentity;
	if (ground <= 0 || ground >= qcvm->num_edicts * qcvm->edict_size || ground % qcvm->edict_size)
		return NULL;
	return PROG_TO_EDICT (ground);
}

static inline qboolean SV_IsPushable (edict_t *ent)
{
	return ent->v.movetype != MOVETYPE_PUSH && ent->v.movetype != MOVETYPE_NONE && ent->v.movetype != MOVETYPE_NOCLIP;
}

static inline qboolean SV_IsSupportPusher (edict_t *pusher)
{
	return pusher && !pusher->free && pusher->v.movetype == MOVETYPE_PUSH && pusher->v.solid == SOLID_BSP;
}

static inline qboolean SV_HasLateralMotion (edict_t *ent)
{
	return SV_IsSupportPusher (ent) && ent->v.skin >= 0 && (ent->v.velocity[0] || ent->v.velocity[1]);
}

static inline float SV_PusherMoveTimeThisFrame (edict_t *pusher)
{
	return CLAMP (0.f, pusher->v.nextthink - pusher->v.ltime, (float)host_frametime);
}

static inline qboolean SV_PusherBoundsOverlapEntity (edict_t *ent, const vec3_t mins, const vec3_t maxs)
{
	return !(
		ent->v.absmin[0] >= maxs[0] || ent->v.absmin[1] >= maxs[1] || ent->v.absmin[2] >= maxs[2] || ent->v.absmax[0] <= mins[0] ||
		ent->v.absmax[1] <= mins[1] || ent->v.absmax[2] <= mins[2]);
}

static inline qboolean SV_PusherContains (edict_t *pusher, const vec3_t origin, edict_t *ent)
{
	return SV_ClipMoveToEntityAtOrigin (pusher, origin, ent->v.origin, ent->v.mins, ent->v.maxs, ent->v.origin, CONTENTMASK_ANYSOLID).startsolid;
}

// physics.c traces motion separately from linking and running touches.
trace_t SV_TracePush (edict_t *ent, vec3_t end, const sv_ignore_edicts_t *ignore_mask, sv_pusher_mode_t mode);
void	SV_ApplyPushTrace (edict_t *ent, const trace_t *trace);

// pushers.c schedules and executes brush movement.
void SV_Physics_Pusher (edict_t *ent, int entity_cap, sv_pusher_mode_t mode);

// pushgrid.c owns the spatial index and the fallback queries.
void SV_BeginPushGrid (int entity_cap, sv_pusher_mode_t mode);
void SV_EndPushGrid (void);
void SV_GatherPushCandidates (sv_push_t *push, edict_t **nearby, sv_pusher_mode_t mode);
int	 SV_GatherFloorCandidates (const vec3_t mins, const vec3_t maxs, edict_t **out);
void SV_OrderPushCandidates (edict_t **out, int num);

// contacts.c plans each push and revalidates each body around
// its touch callbacks. Retain the plan until any rollback is complete.
edict_t *SV_PlanPushContacts (sv_push_t *push, edict_t **nearby, edict_t *root, int entity_cap);
edict_t *SV_RevalidateContact (const sv_push_t *push, int index, qboolean *riding);
qboolean SV_BeginCarry (edict_t *ent, const trace_t *sweep);
edict_t *SV_FinishCarry (const sv_push_t *push, int index, edict_t *block);
void	 SV_ReleasePushContacts (const sv_push_t *push);

// Section ordering and support checks during client and entity movement.
qboolean SV_PusherLeads (edict_t *front, edict_t *back);
qboolean SV_PushersMoveTogether (edict_t *a, edict_t *b);
qboolean SV_SolidFloor (edict_t *ent);
qboolean SV_TraceOverlappingFloor (edict_t *ent, trace_t *trace);
void	 SV_UpdatePusherSupport (int num, sv_client_move_frame_t *client);
void	 SV_UpdateClientMoveFrameAfterQC (edict_t *ent, sv_client_move_frame_t *move_frame);
void	 SV_GroundClientOnFloor (edict_t *ent, const sv_client_move_frame_t *move_frame);
void	 SV_CheckReleasedFloor (edict_t *ent, edict_t *floor, const vec3_t move_velocity);
