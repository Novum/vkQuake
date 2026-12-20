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
// Spatial queries for moving brushes and stacked riders.

#include "quakedef.h"
#include "pushers.h"

double sv_speeds_build_ms, sv_speeds_candidates;
int	   sv_speeds_pushables, sv_speeds_grid_entries;

// Rebuild the spatial hash once per SV_Physics. Each moving brush
// queries nearby entities. Hold their slots until the tick finishes.
// Entities that move during the tick are reinserted at their new position by
// SV_LinkEdict, so entries only need to cover linked positions. Entities
// allocated mid-tick and oversized entities are always tested.
#define PUSH_GRID_CELL_SHIFT 8 // 256 unit cells

typedef struct
{
	edict_t *ent;
	int		 next;
} push_grid_entry_t;

typedef enum
{
	GRID_BODY,
	GRID_SECTION
} push_grid_kind_t;

typedef struct
{
	int head[2];
} push_grid_bucket_t;

static hash_map_t		 *push_grid_map; // cell coords -> lists of bodies and brush edges
static push_grid_entry_t *push_grid_entries;
static edict_t			**push_grid_extra;
static edict_t			 *push_grid_held[MAX_EDICTS];
static int				  push_grid_count;
static qcvm_t			 *push_grid_qcvm; // NULL outside a fast physics tick

typedef struct
{
	int32_t x, y, z;
} push_grid_cell_t;

static uint32_t PushGrid_HashCell (const void *const val)
{
	const push_grid_cell_t *cell = (const push_grid_cell_t *)val;
	return HashCombine (HashInt32 (&cell->x), HashCombine (HashInt32 (&cell->y), HashInt32 (&cell->z)));
}

static int PushGrid_Cell (float v)
{
	// garbage origins (NaN, huge floats from broken QC) must not reach the int conversion
	const float limit = 1 << 23;
	if (!(v >= -limit)) // also catches NaN
		v = -limit;
	else if (v > limit)
		v = limit;
	return ((int)floorf (v)) >> PUSH_GRID_CELL_SHIFT;
}

static void PushGrid_CellRange (const vec3_t absmin, const vec3_t absmax, float inflate, int lo[3], int hi[3])
{
	for (int i = 0; i < 3; i++)
	{
		lo[i] = PushGrid_Cell (absmin[i] - inflate);
		hi[i] = PushGrid_Cell (absmax[i] + inflate);
	}
}

static void PushGrid_Insert (edict_t *ent, push_grid_kind_t kind)
{
	int lo[3], hi[3];
	PushGrid_CellRange (ent->v.absmin, ent->v.absmax, 0, lo, hi);
	if (kind == GRID_SECTION)
		lo[2] = hi[2];
	else if (hi[0] - lo[0] >= 4 || hi[1] - lo[1] >= 4 || hi[2] - lo[2] >= 4)
	{
		// Large bodies would fill too many cells. Test them in every query.
		VEC_PUSH (push_grid_extra, ent);
		return;
	}

	// QuakeC can start or reverse a brush without relinking it. Index
	// the top perimeter by skipping the middle of each interior row.
	for (int x = lo[0]; x <= hi[0]; x++)
	{
		const int stride = kind == GRID_SECTION && x != lo[0] && x != hi[0] ? q_max (1, hi[1] - lo[1]) : 1;
		for (int y = lo[1]; y <= hi[1]; y += stride)
			for (int z = lo[2]; z <= hi[2]; z++)
			{
				push_grid_cell_t		key = {x, y, z};
				push_grid_bucket_t	   *bucket = HashMap_Lookup (push_grid_bucket_t, push_grid_map, &key);
				const int				index = (int)VEC_SIZE (push_grid_entries);
				const push_grid_entry_t entry = {ent, bucket ? bucket->head[kind] : -1};
				VEC_PUSH (push_grid_entries, entry);
				if (bucket)
					bucket->head[kind] = index;
				else
				{
					push_grid_bucket_t first = {{-1, -1}};
					first.head[kind] = index;
					HashMap_Insert (push_grid_map, &key, &first);
				}
			}
	}
}

static void PushGrid_Retain (edict_t *ent)
{
	ED_Retain (ent);
	push_grid_held[push_grid_count++] = ent;
}

void SV_BeginPushGrid (int entity_cap, sv_pusher_mode_t mode)
{
	const qboolean timing = sv_speeds.value && qcvm == &sv.qcvm;
	const double   start = timing ? Sys_DoubleTime () : 0;
	if (!push_grid_map)
		push_grid_map = HashMap_Create (push_grid_cell_t, push_grid_bucket_t, &PushGrid_HashCell, NULL);
	HashMap_Clear (push_grid_map);
	VEC_CLEAR (push_grid_entries);
	VEC_CLEAR (push_grid_extra);
	push_grid_count = 0;
	push_grid_qcvm = qcvm;

	edict_t *ent = NEXT_EDICT (qcvm->edicts);
	for (int i = 1; i < qcvm->num_edicts; ++i, ent = NEXT_EDICT (ent))
	{
		if (ent->free)
			continue;
		if (SV_IsPushable (ent))
		{
			PushGrid_Retain (ent);
			PushGrid_Insert (ent, GRID_BODY);
		}
		else if (i < entity_cap && mode == PUSHER_CONTACTS && SV_IsSupportPusher (ent))
			PushGrid_Insert (ent, GRID_SECTION);
	}

	if (timing)
	{
		sv_speeds_build_ms += (Sys_DoubleTime () - start) * 1000.0;
		sv_speeds_pushables += push_grid_count;
		sv_speeds_grid_entries += (int)VEC_SIZE (push_grid_entries);
	}
}

void SV_EndPushGrid (void)
{
	push_grid_qcvm = NULL;
	while (push_grid_count)
		ED_Release (push_grid_held[--push_grid_count]);
}

// A new edict has no bounds until QuakeC initializes it. Include it in
// every query for the rest of this tick, even if it is never linked.
void SV_PushGridEntityAllocated (edict_t *ent)
{
	if (qcvm != push_grid_qcvm)
		return;
	PushGrid_Retain (ent);
	VEC_PUSH (push_grid_extra, ent);
}

// Keep old cells on relink. Queries deduplicate and test live bounds.
void SV_PushGridEntityLinked (edict_t *ent)
{
	if (qcvm != push_grid_qcvm)
		return;
	if (SV_IsPushable (ent))
		PushGrid_Insert (ent, GRID_BODY);
	else if (ED_Physics (ent)->push_frame != qcvm->physics_frame && SV_IsSupportPusher (ent))
		PushGrid_Insert (ent, GRID_SECTION);
}

// A relink or a multi-cell box can put the same edict in the grid many
// times. Check the reverse index against this query's prefix, so stale
// indices need no clearing and the output always fits MAX_EDICTS.
static inline void PushGrid_AddCandidate (edict_t **out, int *count, edict_t *ent)
{
	sv_physics_state_t *state = ED_Physics (ent);
	if (state->push_candidate < *count && out[state->push_candidate] == ent)
		return;
	state->push_candidate = (uint16_t)*count;
	out[(*count)++] = ent;
}

static int PushGrid_GatherCandidates (const vec3_t mins, const vec3_t maxs, edict_t **out, int num, push_grid_kind_t kind)
{
	int raw = 0;

	// strictly overlapping absboxes always share a cell, and riders touching the
	// pusher overlap it through the +-1 absbox expansion in SV_LinkEdict, so no
	// inflation is needed in theory. The +2 is a safety margin for riders whose
	// ONGROUND/groundentity state outlives actual contact by a small gap (the
	// elevator DIST_EPSILON nudge, float drift); it almost never adds a cell.
	int lo[3], hi[3];
	PushGrid_CellRange (mins, maxs, 2.0f, lo, hi);

	for (int x = lo[0]; x <= hi[0]; x++)
		for (int y = lo[1]; y <= hi[1]; y++)
			for (int z = lo[2]; z <= hi[2]; z++)
			{
				push_grid_cell_t		  key = {x, y, z};
				const push_grid_bucket_t *bucket = HashMap_Lookup (push_grid_bucket_t, push_grid_map, &key);
				for (int i = bucket ? bucket->head[kind] : -1; i >= 0; i = push_grid_entries[i].next)
				{
					PushGrid_AddCandidate (out, &num, push_grid_entries[i].ent);
					++raw;
				}
			}

	const int extra = kind == GRID_BODY ? (int)VEC_SIZE (push_grid_extra) : 0;
	for (int i = 0; i < extra; ++i)
		PushGrid_AddCandidate (out, &num, push_grid_extra[i]);
	if (sv_speeds.value && qcvm == &sv.qcvm)
		sv_speeds_candidates += raw + extra;
	return num;
}

// Vanilla edict order is observable through touches and rollback.
void SV_OrderPushCandidates (edict_t **out, int num)
{
	for (int i = 1; i < num; i++)
	{
		edict_t *key = out[i];
		int		 j = i - 1;
		while (j >= 0 && out[j] > key)
		{
			out[j + 1] = out[j];
			j--;
		}
		out[j + 1] = key;
	}
}

// When the optional push grid is off, query the existing world area tree.
// Each linked entity belongs to just one node, even for large bounds.
static int SV_GatherArea (areanode_t *node, const vec3_t mins, const vec3_t maxs, edict_t **out)
{
	int		count = 0;
	link_t *lists[] = {&node->solid_edicts, &node->trigger_edicts};
	for (int i = 0; i < countof (lists); ++i)
		for (link_t *l = lists[i]->next; l != lists[i]; l = l->next)
			out[count++] = EDICT_FROM_AREA (l);
	if (node->axis >= 0)
	{
		if (maxs[node->axis] > node->dist)
			count += SV_GatherArea (node->children[0], mins, maxs, out + count);
		if (mins[node->axis] < node->dist)
			count += SV_GatherArea (node->children[1], mins, maxs, out + count);
	}
	return count;
}

int SV_GatherFloorCandidates (const vec3_t mins, const vec3_t maxs, edict_t **out)
{
	if (push_grid_qcvm == qcvm)
		return PushGrid_GatherCandidates (mins, maxs, out, 0, GRID_BODY);
	const int count = SV_GatherArea (qcvm->areanodes, mins, maxs, out);
	if (sv_speeds.value && qcvm == &sv.qcvm)
		sv_speeds_candidates += count;
	return count;
}

// Only the leading edges at the starting position can meet another section.
// Center the padded query on the 2 to 4 unit overlap accepted by SV_PusherLeads.
static int PushGrid_GatherSections (edict_t *pusher, edict_t **out, int count)
{
	for (int axis = 0; axis < 2; ++axis)
	{
		const float speed = pusher->v.velocity[axis];
		if (!speed)
			continue;
		vec3_t mins, maxs;
		VectorCopy (pusher->v.absmin, mins);
		VectorCopy (pusher->v.absmax, maxs);
		mins[axis] = maxs[axis] = speed > 0 ? maxs[axis] - 3 : mins[axis] + 3;
		mins[2] = maxs[2] - STEPSIZE;
		maxs[2] += STEPSIZE;
		count = PushGrid_GatherCandidates (mins, maxs, out, count, GRID_SECTION);
	}
	return count;
}

void SV_GatherPushCandidates (sv_push_t *push, edict_t **nearby, sv_pusher_mode_t mode)
{
	edict_t *pusher = push->pusher;

	// Span both the riders' starting positions and the brush destination.
	vec3_t querymins, querymaxs;
	for (int i = 0; i < 3; ++i)
	{
		push->mins[i] = pusher->v.absmin[i] + push->move[i];
		push->maxs[i] = pusher->v.absmax[i] + push->move[i];
		querymins[i] = q_min (pusher->v.absmin[i], push->mins[i]);
		querymaxs[i] = q_max (pusher->v.absmax[i], push->maxs[i]);
	}
	if (push_grid_qcvm == qcvm)
	{
		push->candidates = nearby;
		push->count = PushGrid_GatherCandidates (querymins, querymaxs, nearby, 0, GRID_BODY);
		if (mode == PUSHER_CONTACTS && SV_HasLateralMotion (pusher))
			push->count = PushGrid_GatherSections (pusher, nearby, push->count);
		SV_OrderPushCandidates (nearby, push->count);
	}
	else
	{
		push->count = qcvm->num_edicts - 1;
		if (sv_speeds.value && qcvm == &sv.qcvm)
			sv_speeds_candidates += push->count;
	}
}
